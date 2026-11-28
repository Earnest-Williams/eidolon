#include "peripheral.h"
#include "board_pci.h"
#include "virtpci_wire.h"

enum { MAGIC=0, VERSION=4, ID=8, DEVF=0x10, DEVSEL=0x14, DRVF=0x20,
       DRVSEL=0x24, QSEL=0x30, QMAX=0x34, QNUM=0x38, QREADY=0x44,
       NOTIFY=0x50, INTR=0x60, ACK=0x64, STATUS=0x70, DESC=0x80,
       AVAIL=0x90, USED=0xa0, GEN=0xfc, CONFIG=0x100 };
enum { ST_ACK=1, ST_DRIVER=2, ST_OK=4, ST_FEATURES=8, ST_RESET=64, ST_FAILED=128 };
struct desc { uint64_t addr; uint32_t len; uint16_t flags,next; };
struct available { uint16_t flags,idx,ring[16],used_event; };
struct completion { uint32_t id,len; };
struct used { uint16_t flags,idx; struct completion ring[16]; uint16_t avail_event; };
struct request { uint32_t type,reserved; uint64_t sector; };
_Static_assert(sizeof(struct desc)==16 && sizeof(struct request)==16 &&
               sizeof(struct completion)==8,"VirtIO wire sizes");
static _Alignas(16) volatile struct desc desc[16];
static _Alignas(2) volatile struct available avail;
static _Alignas(4) volatile struct used used;
static _Alignas(16) volatile struct request header;
static _Alignas(16) volatile unsigned char data[AV_MAX_DATA];
static volatile unsigned char reply;
static int quarantined;

uint32_t av_rd(uint64_t a,unsigned bytes) {
    if (bytes==1) return *(volatile const uint8_t *)(uintptr_t)a;
    if (bytes==2) return *(volatile const uint16_t *)(uintptr_t)a;
    return *(volatile const uint32_t *)(uintptr_t)a;
}
void av_wr(uint64_t a,unsigned bytes,uint32_t v) {
    if (bytes==1) *(volatile uint8_t *)(uintptr_t)a=v;
    else if (bytes==2) *(volatile uint16_t *)(uintptr_t)a=v;
    else *(volatile uint32_t *)(uintptr_t)a=v;
}
void av_fence(void) { __asm__ volatile("dsb sy" ::: "memory"); }
uint64_t av_ticks(void) {
    uint64_t v; __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(v)); return v;
}
uint64_t av_budget(void) {
    uint64_t f; __asm__ volatile("mrs %0,cntfrq_el0":"=r"(f)); return f ? f/2+1 : 1;
}
#define fence av_fence
#define ticks av_ticks
#define budget av_budget
struct link { uint64_t tag, common, notify, device, isr; unsigned kind, nlen, mult; int pci; };
static unsigned mapping(unsigned off,unsigned *bytes) {
    switch (off) {
    case DEVSEL: return 0;
    case DEVF: return 4;
    case DRVSEL: return 8;
    case DRVF: return 12;
    case STATUS: *bytes=1; return 20;
    case GEN: *bytes=1; return 21;
    case QSEL: *bytes=2; return 22;
    case QMAX: case QNUM: *bytes=2; return 24;
    case QREADY: *bytes=2; return 28;
    case DESC: return 32;
    case DESC+4: return 36;
    case AVAIL: return 40;
    case AVAIL+4: return 44;
    case USED: return 48;
    case USED+4: return 52;
    default: return 0;
    }
}
static uint32_t rd(const struct link *l,unsigned off) {
    if (!l->pci) return av_rd(l->common+off,4);
    if (off>=CONFIG) return av_rd(l->device+off-CONFIG,4);
    if (off==INTR) { if (l->isr) (void)av_rd(l->isr,1); return 0; }
    unsigned bytes=4,reg=mapping(off,&bytes);
    return av_rd(l->common+reg,bytes);
}
static void wr(const struct link *l,unsigned off,uint32_t v) {
    if (!l->pci) { av_wr(l->common+off,4,v); return; }
    if (off==NOTIFY) {
        uint64_t n=(uint64_t)av_rd(l->common+30,2)*l->mult;
        if (!(n&1) && n+2<=l->nlen) av_wr(l->notify+n,2,v);
        return;
    }
    unsigned bytes=4,reg=mapping(off,&bytes);
    av_wr(l->common+reg,bytes,v);
}
static void addr(const struct link *l,unsigned off,const volatile void *p) {
    uint64_t v=(uintptr_t)p; wr(l,off,(uint32_t)v); wr(l,off+4,(uint32_t)(v>>32));
}
static int reset(const struct link *l) {
    wr(l,STATUS,0); fence();
    uint64_t start=ticks(), t=budget();
    for (unsigned i=0;i<4000000 && ticks()-start<t;++i) if (!rd(l,STATUS)) {
        fence(); return 1;
    }
    quarantined=1;
    av_dtag("D-quarantine",l->tag); av_dend();
    return 0;
}
static int parameters(const struct link *l,struct av_caps *c,uint32_t *gen) {
    for (unsigned i=0;i<8;++i) {
        *gen=rd(l,GEN); fence();
        c->sectors=rd(l,CONFIG)|((uint64_t)rd(l,CONFIG+4)<<32);
        c->segment_size=c->offered&AV_SIZE_MAX?rd(l,CONFIG+8):0;
        c->segments=c->offered&AV_SEG_MAX?rd(l,CONFIG+12):1;
        c->logical=c->offered&AV_BLK_SIZE?rd(l,CONFIG+20):512;
        fence();
        if (*gen==rd(l,GEN)) return 1;
    }
    return 0;
}
static unsigned submit(const struct link *l,const struct av_caps *c,const struct av_plan *p,
                       unsigned seq,uint64_t sector,uint32_t gen) {
    if (!av_verify(c,p)) return 0;
    if (c->kind==AV_BLK && (rd(l,GEN)!=gen || sector%(p->bytes/512) ||
        sector>c->sectors-p->bytes/512)) return 0;
    header.type=0; header.reserved=0; header.sector=sector; reply=255;
    unsigned offset=0;
    for (unsigned i=0;i<p->bytes;++i) data[i]=0;
    for (unsigned i=0;i<p->count;++i) {
        struct av_op op=p->ops[i];
        const volatile void *b;
        if (op.kind==AV_HEADER) b=&header;
        else if (op.kind==AV_STATUS) b=&reply;
        else { b=&data[offset]; offset+=op.bytes; }
        const unsigned next=i+1<p->count;
        desc[i].addr=(uintptr_t)b; desc[i].len=op.bytes;
        desc[i].flags=(op.kind!=AV_HEADER ? 2u : 0u)|next;
        desc[i].next=next?(uint16_t)(i+1):0;
    }
    avail.ring[seq&(p->queue-1u)]=0; fence();
    avail.idx=(uint16_t)(seq+1); fence();
    wr(l,NOTIFY,0);
    uint64_t start=ticks(), t=budget();
    for (unsigned i=0;i<4000000 && ticks()-start<t;++i) {
        if (rd(l,STATUS)&(ST_RESET|ST_FAILED)) return 0;
        uint16_t idx=used.idx;
        if (idx==seq) continue;
        fence();
        uint32_t ident=used.ring[seq&(p->queue-1u)].id;
        uint32_t len=used.ring[seq&(p->queue-1u)].len;
        if (idx!=seq+1 || ident) return 0;
        uint32_t pending=rd(l,INTR)&3u; if (pending) wr(l,ACK,pending);
        if (c->kind==AV_BLK)
            return len==p->bytes+1u && !reply && rd(l,GEN)==gen ? p->bytes : 0;
        return len && len<=p->bytes ? len : 0;
    }
    return 0;
}
static uint64_t digest(unsigned n) {
    uint64_t h=UINT64_C(0xcbf29ce484222325);
    for (unsigned i=0;i<n;++i) { h^=data[i]; h*=UINT64_C(0x100000001b3); }
    return h;
}

static int run_link(const struct link *l) {
    uint64_t a=l->tag;
    unsigned kind=l->kind;
    if (quarantined || rd(l,STATUS)!=0) {
        av_dtag("D-skip",a); av_dnum(quarantined?1:3); av_dend(); return !quarantined;
    }
    if (!reset(l)) return 0;
    wr(l,STATUS,ST_ACK); wr(l,STATUS,ST_ACK|ST_DRIVER); fence();
    struct av_caps c={.kind=kind};
    wr(l,DEVSEL,0); fence(); c.offered=rd(l,DEVF);
    wr(l,DEVSEL,1); fence(); c.offered|=(uint64_t)rd(l,DEVF)<<32;
    unsigned reason=1;
    if (!(c.offered&AV_VERSION_1) || (c.offered&AV_ACCESS_PLATFORM)) goto fail;
    uint64_t enabled=AV_VERSION_1;
    if (kind==AV_BLK) enabled|=c.offered&(AV_SIZE_MAX|AV_SEG_MAX|AV_RO|AV_BLK_SIZE);
    wr(l,DRVSEL,0); wr(l,DRVF,(uint32_t)enabled);
    wr(l,DRVSEL,1); wr(l,DRVF,(uint32_t)(enabled>>32));
    wr(l,STATUS,ST_ACK|ST_DRIVER|ST_FEATURES); fence();
    reason=2;
    if ((rd(l,STATUS)&(ST_FEATURES|ST_RESET|ST_FAILED))!=ST_FEATURES) goto fail;
    wr(l,QSEL,0); fence(); c.qmax=rd(l,QMAX);
    if (l->pci) {
        uint64_t n=(uint64_t)av_rd(l->common+30,2)*l->mult;
        if ((n&1) || n+2>l->nlen) goto fail;
    }
    uint32_t gen=0;
    reason=3;
    if (kind==AV_BLK && !parameters(l,&c,&gen)) goto fail;
    struct av_plan p;
    reason=4;
    if (!av_compile(&c,&p) || !av_verify(&c,&p) || rd(l,QREADY)) goto fail;
    av_dtag("D-plan",a); av_dnum(kind); av_dnum(c.offered); av_dnum(enabled);
    av_dnum(c.qmax); av_dnum(p.queue); av_dnum(c.sectors); av_dnum(c.logical);
    av_dnum(c.segment_size); av_dnum(c.segments); av_dnum(p.bytes); av_dnum(p.count);
    for (unsigned i=0;i<p.count;++i) { av_dnum(p.ops[i].kind); av_dnum(p.ops[i].bytes); }
    av_dend();
    avail.flags=1; avail.idx=0; used.flags=0; used.idx=0;
    fence(); wr(l,QNUM,p.queue);
    addr(l,DESC,desc); addr(l,AVAIL,&avail); addr(l,USED,&used);
    fence(); wr(l,QREADY,1); fence();
    wr(l,STATUS,ST_ACK|ST_DRIVER|ST_FEATURES|ST_OK); fence();
    reason=5;
    for (unsigned i=0;i<(kind==AV_BLK?2u:1u);++i) {
        uint64_t sector=i ? c.sectors-p.bytes/512u : 0;
        unsigned n=submit(l,&c,&p,i,sector,gen);
        if (!n) goto fail;
        av_dtag("D-io",a); av_dnum(sector); av_dnum(n);
        /* Never log random material or a digest derived from it. */
        av_dnum(kind==AV_BLK?digest(n):0); av_dend();
    }
    if (reset(l)) {
        for (unsigned i=0;i<p.bytes;++i) data[i]=0;
        av_dtag("D-pass",a); av_dend();
        return 1;
    }
    return 0;
fail:
    av_dtag("D-fail",a); av_dnum(reason); av_dend();
    wr(l,STATUS,rd(l,STATUS)|ST_FAILED); fence();
    if (!reset(l)) return 0;
    for (unsigned i=0;i<AV_MAX_DATA;++i) data[i]=0;
    return 1;
}

void av_attach(uint64_t a,uint64_t span,uint32_t parent,uint32_t type,uint32_t line,uint32_t flags) {
    /* Scope this DMA executor to coherent, directly mapped QEMU virt MMIO.
     * Values outside the emulator's fixed aperture never reach the executor. */
    if (a<0x0a000000 || a>=0x0a004000 || (a&0x1ff) || span!=0x200 ||
        av_rd(a+MAGIC,4)!=0x74726976) return;
    uint32_t kind=av_rd(a+ID,4);
    if (kind!=AV_BLK && kind!=AV_RNG) return;
    av_dtag("D-resource",a); av_dnum(kind); av_dnum(span); av_dnum(parent); av_dnum(type);
    av_dnum(line); av_dnum(flags); av_dend();
    if (av_rd(a+VERSION,4)!=2) { av_dtag("D-skip",a); av_dnum(2); av_dend(); return; }
    const struct link l={.tag=a,.common=a,.kind=kind};
    (void)run_link(&l);
}

int av_attach_virtpci(uint64_t cfg,unsigned kind,const struct av_pci_bar bars[6]) {
    uint8_t cap_bytes[256];
    for (unsigned i=0;i<sizeof(cap_bytes);i+=4) {
        uint32_t word=av_rd(cfg+i,4);
        for (unsigned j=0;j<4;++j) cap_bytes[i+j]=(uint8_t)(word>>(8*j));
    }
    struct av_virtpci decoded;
    if (!av_virtpci_decode(cap_bytes,kind,bars,&decoded)) {
        av_dtag("D-pci-refuse",cfg); av_dend(); return 1;
    }
    const struct link l={.tag=cfg,.kind=kind,.pci=1,.common=decoded.common.address,
        .notify=decoded.notify.address,.isr=decoded.isr.address,.device=decoded.device.address,
        .nlen=decoded.notify.length,.mult=decoded.multiplier};
    av_dtag("D-pci",cfg); av_dnum(kind); av_dnum(l.common); av_dnum(l.notify); av_dnum(l.device); av_dend();
    return run_link(&l);
}
