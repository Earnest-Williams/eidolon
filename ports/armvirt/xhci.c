#include "board_pci.h"
#include "usbdesc.h"
#include "usb_class.h"

enum { RING=256, MAXSLOT=32 };
enum { HALTED=1, CNR=1<<11, RUN=1, RESET=2, CCS=1, PED=2, PR=16, PP=1<<9 };
struct trb { uint64_t ptr; uint32_t status,control; };
struct erst { uint64_t address; uint32_t size,reserved; };
_Static_assert(sizeof(struct trb)==16 && sizeof(struct erst)==16,"xHCI wire layout");
static _Alignas(4096) volatile struct trb commands[RING], events[RING], transfers[RING];
static _Alignas(4096) volatile struct trb io[2][RING];
static _Alignas(64) struct erst event_segment;
static _Alignas(64) uint64_t dcbaa[MAXSLOT+1];
static _Alignas(64) uint32_t input[16*33], output[16*32];
static _Alignas(4096) uint8_t data[4096];
static int quarantine;
extern int av_usb_class_enabled;

struct xhc { uint64_t key, op, intr, door; unsigned ci,ei,ti,cycle,stride,slots,xi[2]; };
static uint64_t pa(const volatile void *p) { return (uintptr_t)p; }
static uint32_t rd(uint64_t a) { return av_rd(a,4); }
static void wr(uint64_t a,uint32_t v) { av_wr(a,4,v); }
static void ptr(uint64_t a,uint64_t v) { wr(a,(uint32_t)v); wr(a+4,(uint32_t)(v>>32)); }
static int fits(uint64_t off,uint64_t need,uint64_t span) { return off<=span && need<=span-off; }
static int waitset(uint64_t a,uint32_t mask,uint32_t want) {
    uint64_t start=av_ticks(),b=av_budget();
    for (unsigned i=0;i<4000000 && av_ticks()-start<b;++i)
        if ((rd(a)&mask)==want) return 1;
    return 0;
}
static void settrb(volatile struct trb *t,uint64_t p,uint32_t s,uint32_t ctl) {
    t->ptr=p; t->status=s; av_fence(); t->control=ctl; av_fence();
}
static int next_event(struct xhc *x,unsigned kind,uint64_t expected,struct trb *out,int *timed) {
    if (timed) *timed=0;
    uint64_t start=av_ticks(),b=av_budget();
    for (unsigned i=0;i<4000000 && av_ticks()-start<b;++i) {
        volatile const struct trb *e=&events[x->ei];
        uint32_t ctl=e->control;
        if ((ctl&1)!=x->cycle) continue;
        av_fence();
        out->control=ctl; out->status=e->status; out->ptr=e->ptr;
        if (++x->ei==RING) { x->ei=0; x->cycle^=1; }
        ptr(x->intr+24,pa(&events[x->ei])|8u);
        unsigned type=(ctl>>10)&63u;
        if (type==kind && out->ptr==expected) return 1;
        if (kind==32 && type==32) return 0; /* short/stalled control TD or unexpected completion */
        if (type!=34 && !(kind==33 && type==32)) return 0;
    }
    if (timed) *timed=1;
    return 0;
}
static int command(struct xhc *x,unsigned kind,unsigned slot,uint64_t value,unsigned *got) {
    if (x->ci>=RING-1) return 0;
    volatile struct trb *c=&commands[x->ci++];
    settrb(c,value,0,1u|(kind<<10)|(slot<<24));
    wr(x->door,0);
    struct trb result;
    if (!next_event(x,33,pa(c),&result,0) || (result.status>>24)!=1) return 0;
    unsigned s=result.control>>24;
    if (got) *got=s;
    return slot?s==slot:1;
}
static int control_out(struct xhc *x,unsigned slot,uint8_t type,uint8_t req,uint16_t value,uint16_t index) {
    if (x->ti>RING-3) return 0;
    unsigned i=x->ti; x->ti+=2;
    uint64_t s=type|((uint64_t)req<<8)|((uint64_t)value<<16)|((uint64_t)index<<32);
    settrb(&transfers[i+1],0,0,1u|(4u<<10)|(1u<<5)|(1u<<16));
    settrb(&transfers[i],s,8,1u|(2u<<10)|(1u<<6));
    wr(x->door+4*slot,1);
    struct trb r;
    return next_event(x,32,pa(&transfers[i+1]),&r,0) && r.status==1u<<24 &&
           (r.control>>24)==slot && ((r.control>>16)&31)==1;
}

/* Exactly one outstanding TD. DMA can only reach the owned aligned page. */
static int normal(struct xhc *x,unsigned slot,const struct av_usb_ep *e,unsigned ring,unsigned n) {
    if (ring>=2 || x->xi[ring]>=RING-1 || n>sizeof(data) || !n) return -1;
    unsigned dci=av_usb_dci(e);
    volatile struct trb *t=&io[ring][x->xi[ring]++];
    settrb(t,pa(data),n,1u|(1u<<10)|(1u<<5)|((e->address&128)?4u:0u));
    wr(x->door+4*slot,dci);
    struct trb r;
    int timed;
    if (!next_event(x,32,pa(t),&r,&timed)) return timed?-1:-2;
    if ((r.control>>24)!=slot || ((r.control>>16)&31)!=dci) return -2;
    unsigned cc=r.status>>24, residue=r.status&0xffffff;
    if ((cc!=1 && cc!=13) || residue>n) return -2;
    return (int)(n-residue);
}
static void ep_context(struct xhc *x,const struct av_usb_ep *e,unsigned ring) {
    unsigned d=av_usb_dci(e);
    uint32_t *p=&input[x->stride*(d+1)];
    unsigned type=e->type+(e->address&128?4u:0u);
    uint64_t a=pa(io[ring]);
    input[1]|=UINT32_C(1)<<d;
    p[0]=(uint32_t)e->interval<<16;
    p[1]=((uint32_t)e->packet<<16)|((uint32_t)e->burst<<8)|(type<<3)|(3u<<1);
    p[2]=(uint32_t)a|1u; p[3]=(uint32_t)(a>>32);
    p[4]=((uint32_t)e->esit<<16)|e->packet;
}
static int configure(struct xhc *x,unsigned slot,const struct av_usb_recipe *r) {
    unsigned stride=x->stride, count=r->out.address?2:1;
    /* Keep the original slot route and port. Never overwrite live EP0 context. */
    for (unsigned i=stride*2;i<sizeof(input)/sizeof(*input);++i) input[i]=0;
    for (unsigned j=0;j<count;++j) {
        x->xi[j]=0;
        for (unsigned i=0;i<RING;++i) settrb(&io[j][i],0,0,0);
    }
    unsigned last=av_usb_dci(&r->in), out=av_usb_dci(&r->out);
    if (out>last) last=out;
    input[0]=0; input[1]=1;
    input[stride]=(input[stride]&0x07ffffffu)|(last<<27);
    ep_context(x,&r->in,0);
    if (out) ep_context(x,&r->out,1);
    av_fence();
    return command(x,12,slot,pa(input),0) && control_out(x,slot,0,9,r->config,0);
}

static uint32_t le32(const uint8_t *p) {
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint64_t hash(const uint8_t *p,unsigned n) {
    uint64_t h=UINT64_C(0xcbf29ce484222325);
    for (unsigned i=0;i<n;++i) { h^=p[i]; h*=UINT64_C(0x100000001b3); }
    return h;
}
static int bot(struct xhc *x,unsigned slot,const struct av_usb_recipe *r,unsigned opcode,
               const struct av_usb_read *read,uint32_t tag,uint8_t *result) {
    if (!av_usb_cdb(opcode,read,data,tag)) return -1;
    unsigned n=le32(data+8);
    if (n>sizeof(data) || (n && !result)) return -1;
    if (normal(x,slot,&r->out,1,31)!=31) return -1;
    int got=0;
    if (n) {
        got=normal(x,slot,&r->in,0,n);
        if (got<0) return -1;
        for (int i=0;i<got;++i) result[i]=data[i];
    }
    if (normal(x,slot,&r->in,0,13)!=13 || le32(data)!=0x53425355 || le32(data+4)!=tag) return -1;
    unsigned residue=le32(data+8), status=data[12];
    if (residue>n || status>1) return -1;
    if (status==1) return 0;
    return !residue && (unsigned)got==n ? 1 : -1;
}
static int hid_report_valid(unsigned kind,const uint8_t *p,unsigned n) {
    if (kind==AV_MOUSE) return n==3;
    if (n!=8) return 0;
    /* Rollover/error usages 1..3 do not describe individual key presses. */
    for (unsigned i=2;i<8;++i) if (p[i] && p[i]<4) return 0;
    return 1;
}
static void trial(struct xhc *x,unsigned port,unsigned slot,const struct av_usb_recipe *r) {
    av_dtag("C-build",x->key); av_dnum(port); av_dnum(r->kind); av_dnum(r->config); av_dnum(r->iface);
    av_dnum(r->in.address); av_dnum(r->in.packet); av_dnum(r->in.interval); av_dnum(r->in.burst);
    av_dnum(r->out.address); av_dnum(r->out.packet); av_dnum(r->out.burst); av_dnum(r->report); av_dnum(r->count);
    for (unsigned i=0;i<r->count;++i) av_dnum(r->ops[i]);
    av_dend();
    uint8_t result[AV_USB_DATA];
    struct av_usb_read read[2]={{0,0},{0,0}};
    uint32_t tag=1;
    unsigned at=0;
    for (;at<r->count;++at) switch (r->ops[at]) {
    case AV_USB_CONFIGURE: if (!configure(x,slot,r)) goto failed; break;
    case AV_USB_BOOT_PROTOCOL:
        if (!control_out(x,slot,0x21,0x0b,0,r->iface)) goto failed;
        break;
    case AV_USB_IDLE:
        if (!control_out(x,slot,0x21,0x0a,0,r->iface)) goto failed;
        break;
    case AV_USB_REPORT: {
        av_dtag("C-ready",x->key); av_dnum(port); av_dnum(r->kind); av_dend();
        for (unsigned i=0;i<12;++i) {
            int n=normal(x,slot,&r->in,0,r->report);
            if (n==-1) break;
            if (n!=r->report) goto failed;
            if (!hid_report_valid(r->kind,data,(unsigned)n)) continue;
            unsigned changed=0;
            for (unsigned j=0;j<(unsigned)n;++j)
                if (j!=1 || r->kind!=AV_KEYBOARD) changed|=data[j];
            if (!changed) continue;
            av_dtag("C-report",x->key); av_dnum(port); av_dnum(r->kind);
            for (unsigned j=0;j<(unsigned)n;++j) av_dnum(j==1 && r->kind==AV_KEYBOARD?0:data[j]);
            av_dend(); goto passed;
        }
        av_dtag("C-no-input",x->key); av_dnum(port); av_dend(); return;
    }
    case AV_USB_READY: {
        int st=bot(x,slot,r,0,0,tag++,0);
        if (st==0) {
            if (bot(x,slot,r,3,0,tag++,result)!=1) goto failed;
            st=bot(x,slot,r,0,0,tag++,0);
        }
        if (st!=1) goto failed;
        break;
    }
    case AV_USB_CAPACITY:
        if (bot(x,slot,r,0x25,0,tag++,result)!=1 || !av_usb_media(result,read)) goto failed;
        av_dtag("C-media",x->key); av_dnum(port); av_dnum(read[1].lba); av_dnum(read[0].bytes); av_dend();
        break;
    case AV_USB_READ:
        for (unsigned i=0;i<2;++i) {
            if (bot(x,slot,r,0x28,&read[i],tag++,result)!=1) goto failed;
            av_dtag("C-read",x->key); av_dnum(port); av_dnum(read[i].lba); av_dnum(read[i].bytes);
            av_dnum(hash(result,read[i].bytes)); av_dend();
        }
        break;
    default: goto failed;
    }
passed:
    av_dtag("C-pass",x->key); av_dnum(port); av_dnum(r->kind); av_dend(); return;
failed:
    av_dtag("C-fail",x->key); av_dnum(port); av_dnum(at); av_dend();
}
static int getdesc(struct xhc *x,unsigned slot,unsigned type,unsigned index,unsigned len) {
    if (len>sizeof(data) || x->ti>RING-4) return 0;
    unsigned i=x->ti; x->ti+=3;
    for (unsigned j=0;j<len;++j) data[j]=0;
    uint64_t setup=UINT64_C(0x680)|((uint64_t)((type<<8)|index)<<16)|((uint64_t)len<<48);
    settrb(&transfers[i+2],0,0,1u|(4u<<10)|(1u<<5));
    settrb(&transfers[i+1],pa(data),len,1u|(3u<<10)|(1u<<16)|(1u<<2));
    settrb(&transfers[i],setup,8,1u|(2u<<10)|(1u<<6)|(3u<<16));
    wr(x->door+4*slot,1);
    struct trb result;
    return next_event(x,32,pa(&transfers[i+2]),&result,0) && (result.status>>24)==1 &&
           !(result.status&0xffffff) && (result.control>>24)==slot && ((result.control>>16)&31)==1;
}
static void fields(const uint8_t *p,unsigned n) { for (unsigned i=0;i<n;++i) av_dnum(p[i]); }

static int enumerate(struct xhc *x,unsigned port,unsigned speed,unsigned slot) {
    for (unsigned i=0;i<sizeof(input)/sizeof(*input);++i) input[i]=0;
    for (unsigned i=0;i<sizeof(output)/sizeof(*output);++i) output[i]=0;
    for (unsigned i=0;i<RING;++i) settrb(&transfers[i],0,0,0);
    x->ti=0;
    dcbaa[slot]=pa(output);
    unsigned stride=x->stride;
    uint32_t *sc=&input[stride],*ep=&input[stride*2];
    unsigned mps=speed==4?512:speed==3?64:8;
    input[1]=3;
    sc[0]=(speed<<20)|(1u<<27);
    sc[1]=port<<16;
    ep[1]=(mps<<16)|(4u<<3)|(3u<<1);
    ep[2]=(uint32_t)pa(transfers)|1u;
    ep[3]=(uint32_t)(pa(transfers)>>32);
    ep[4]=8;
    av_fence();
    if (!command(x,11,slot,pa(input),0)) return 0;
    if (!getdesc(x,slot,1,0,8) || data[0]!=18 || data[1]!=1) return 0;
    if (speed==1 && data[7]!=mps) {
        unsigned n=data[7];
        if (n!=16 && n!=32 && n!=64) return 0;
        input[1]=2; ep[1]=(n<<16)|(4u<<3)|(3u<<1); av_fence();
        if (!command(x,13,slot,pa(input),0)) return 0;
    }
    if (!getdesc(x,slot,1,0,18) || !av_usb_device(data,18,speed)) return 0;
    unsigned configurations=data[17];
    struct av_usb_recipe recipe;
    int bound=0;
    av_dtag("U-device",x->key); av_dnum(port); av_dnum(speed);
    av_dnum(av_usb16(data+8)); av_dnum(av_usb16(data+10)); av_dnum(av_usb16(data+2));
    fields(data+4,4); av_dnum(configurations); av_dend();
    for (unsigned i=0;i<configurations;++i) {
        if (!getdesc(x,slot,2,i,9) || data[0]!=9 || data[1]!=2) return 0;
        unsigned len=av_usb16(data+2);
        if (len<9 || len>sizeof(data) || !getdesc(x,slot,2,i,len) ||
            !av_usb_config(data,len)) return 0;
        unsigned cfg=data[5],iface=0,alt=0;
        av_dtag("U-config",x->key); av_dnum(port); av_dnum(cfg); av_dnum(len); av_dnum(data[4]); av_dend();
        for (unsigned at=9;at<len;at+=data[at]) {
            if (data[at+1]==4) {
                iface=data[at+2]; alt=data[at+3];
                av_dtag("U-interface",x->key); av_dnum(port); av_dnum(cfg); fields(data+at+2,6); av_dend();
            } else if (data[at+1]==5) {
                av_dtag("U-endpoint",x->key); av_dnum(port); av_dnum(cfg); av_dnum(iface); av_dnum(alt);
                fields(data+at+2,2); av_dnum(av_usb16(data+at+4)); av_dnum(data[at+6]); av_dend();
            } else if (data[at+1]==0x30) {
                av_dtag("U-ss-companion",x->key); av_dnum(port); av_dnum(cfg); av_dnum(iface); av_dnum(alt);
                fields(data+at+2,2); av_dnum(av_usb16(data+at+4)); av_dend();
            }
        }
        if (av_usb_class_enabled && configurations==1) {
            bound=av_usb_build(data,len,speed,&recipe) && av_usb_verify(data,len,speed,&recipe);
        }
    }
    if (av_usb_class_enabled) {
        if (bound) trial(x,port,slot,&recipe);
        else { av_dtag("C-unbound",x->key); av_dnum(port); av_dend(); }
    }
    return 1;
}

int av_xhci(uint64_t cfg,uint64_t base,uint64_t len) {
    if (quarantine) return 0;
    unsigned cap=rd(base)&255u, hcs=rd(base+4), hcs2=rd(base+8), hcc=rd(base+16);
    unsigned ports=hcs>>24, slots=hcs&255u;
    uint64_t door=rd(base+20)&~3u, rt=rd(base+24)&~31u;
    uint64_t end=cap+0x400+16*ports, doorsz=4*(MAXSLOT+1);
    if (cap<0x20 || (cap&3) || !ports || ports>32 || !slots || !(hcs&0x7ff00) ||
        (hcs2&0xffe00000) || !fits(cap,0x400+16*ports,len) || !fits(rt,0x40,len) ||
        !fits(door,doorsz,len) || rt<end || door<end ||
        !(rt+0x40<=door || door+doorsz<=rt)) return 1;
    struct xhc x={.key=cfg,.op=base+cap,.intr=base+rt+32,.door=base+door,
                  .stride=(hcc&4)?16u:8u,.cycle=1,.slots=slots<MAXSLOT?slots:MAXSLOT};
    wr(x.op,0);
    if (!waitset(x.op+4,HALTED|CNR,HALTED)) goto unsafe;
    wr(x.op,RESET);
    if (!waitset(x.op,RESET,0) || !waitset(x.op+4,HALTED|CNR,HALTED)) goto unsafe;
    if (!(rd(x.op+8)&1)) return 1; /* 4 KiB pages required */
    for (unsigned i=0;i<RING;++i) {
        settrb(&commands[i],0,0,0); settrb(&events[i],0,0,0);
    }
    for (unsigned i=0;i<=MAXSLOT;++i) dcbaa[i]=0;
    event_segment=(struct erst){pa(events),RING,0};
    av_fence();
    wr(x.op+0x38,x.slots); ptr(x.op+0x30,pa(dcbaa)); ptr(x.op+0x18,pa(commands)|1u);
    wr(x.intr,0); wr(x.intr+8,1); ptr(x.intr+24,pa(events)); ptr(x.intr+16,pa(&event_segment));
    wr(x.op,RUN);
    unsigned found=0,errors=0;
    if (!waitset(x.op+4,HALTED,0)) { ++errors; goto stop; }
    av_dtag("U-host",cfg); av_dnum(base); av_dnum(ports); av_dnum(x.slots); av_dend();
    for (unsigned port=1;port<=ports;++port) {
        uint64_t p=x.op+0x400+16*(port-1);
        unsigned ps=rd(p);
        av_dtag("U-port",cfg); av_dnum(port); av_dnum(ps); av_dend();
        if (!(ps&CCS)) continue;
        if (!(ps&PED)) {
            wr(p,(ps&PP)|PR);
            if (!waitset(p,PR|PED|CCS,PED|CCS)) { ++errors; continue; }
            ps=rd(p);
        }
        unsigned speed=(ps>>10)&15u,slot=0;
        if (speed<1 || speed>4) { ++errors; continue; }
        if (!command(&x,9,0,0,&slot) || !slot || slot>x.slots) { ++errors; break; }
        if (enumerate(&x,port,speed,slot)) ++found;
        else { ++errors; av_dtag("U-port-fail",cfg); av_dnum(port); av_dend(); }
        if (!command(&x,10,slot,0,0)) { ++errors; break; }
        dcbaa[slot]=0;
    }
stop:
    wr(x.op,0);
    if (!waitset(x.op+4,HALTED,HALTED)) goto unsafe;
    wr(x.op,RESET);
    if (!waitset(x.op,RESET,0) || !waitset(x.op+4,HALTED|CNR,HALTED)) goto unsafe;
    av_dtag("U-done",cfg); av_dnum(found); av_dnum(errors); av_dend(); return 1;
unsafe:
    quarantine=1;
    av_dtag("U-quarantine",cfg); av_dend();
    return 0;
}
