#include "nvme.h"
#include "trial_wire.h"
#include "serial.h"
#ifdef EIDOLON_NVME_FRAME_LEASES
#include "../guest/frame_seed.h"
#include "../guest/byte_ops.h"
#endif
#ifdef EIDOLON_NATIVE_FS
#include "efs.h"
static const uint8_t fixture_id[16]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
#ifdef EIDOLON_BOOTFS
#include "bootfs.h"
#else
void efs_fixture(efs_device,const uint8_t [16]);
#endif
#endif

/* Q35 fixture: coherent PCI DMA, identity map, one command in flight. */
enum { DEPTH=16, PAGE=4096, CAP=0, CC=0x14, CSTS=0x1c, AQA=0x24,
       ASQ=0x28, ACQ=0x30, DBS=0x1000 };
enum ctrl_state { CTRL_RECOVERING, CTRL_USABLE, CTRL_UNCERTAIN, CTRL_OFFLINE };
struct submission { uint32_t d[16]; };
struct completion { uint32_t value, reserved; uint16_t head, sqid, cid, status; };
_Static_assert(sizeof(struct submission)==64 && sizeof(struct completion)==16,"NVMe wire");
#ifdef EIDOLON_NVME_FRAME_LEASES
static volatile struct submission *asq,*iosq;
static volatile struct completion *acq,*iocq;
static uint8_t *page;
#else
static _Alignas(PAGE) volatile struct submission asq[DEPTH], iosq[DEPTH];
static _Alignas(PAGE) volatile struct completion acq[DEPTH], iocq[DEPTH];
static _Alignas(PAGE) uint8_t page[PAGE];
#endif
#if !defined(EIDOLON_NATIVE_FS) || defined(EIDOLON_BOOTFS)
static uint8_t media_page[PAGE]; /* never owned by DMA */
#endif
struct queue {
    volatile struct submission *sq;
    volatile struct completion *cq;
    unsigned qid, tail, head, phase;
};
struct ctrl {
    uintptr_t bar;
    pci_address address;
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
    uint32_t pci_id, pci_class;
#endif
    unsigned stride, depth, cid, readonly;
    enum ctrl_state state;
#ifdef EIDOLON_NVME_RESET_FIXTURE
    unsigned test_flushes;
#endif
    uint32_t nsid;
    uint64_t sectors;
    uint32_t reads, writes, flushes;
    struct queue admin, io;
#ifdef EIDOLON_NVME_FRAME_LEASES
    fp_lease leases[FRAME_SEED_NVME_FRAMES];
    uint64_t tokens[FRAME_SEED_NVME_FRAMES];
    unsigned dma_active, dma_quarantined;
#endif
};
static void fence(void) { __asm__ volatile("mfence" ::: "memory"); }
static void pause(void) { __asm__ volatile("pause" ::: "memory"); }
static uint32_t rd(const struct ctrl *c,unsigned reg) {
    return *(volatile const uint32_t *)(c->bar+reg);
}
static void wr(const struct ctrl *c,unsigned reg,uint32_t value) {
    *(volatile uint32_t *)(c->bar+reg)=value;
}
static void wr64(const struct ctrl *c,unsigned reg,uint64_t value) {
    wr(c,reg,(uint32_t)value); wr(c,reg+4,(uint32_t)(value>>32));
}
static uint64_t pci_bar(pci_address a) {
    const uint32_t low=q35_pci_read32(a,0x10);
    if ((low&1u) || ((low&6u)!=0 && (low&6u)!=4)) return 0;
    uint64_t bar=low&~15u;
    if ((low&6u)==4u) bar|=(uint64_t)q35_pci_read32(a,0x14)<<32;
    return bar;
}
static int ready(const struct ctrl *c,unsigned state) {
    for (unsigned i=0;i<10000000;++i) {
        uint32_t v=rd(c,CSTS);
        if (v==UINT32_MAX) return 0;
        if ((v&1)==state && (!state || !(v&2))) return 1;
        if (state && (v&2)) return 0;
        pause();
    }
    return 0;
}
#ifdef EIDOLON_NVME_FRAME_LEASES
static int dma_take(struct ctrl *c) {
    fp_pool *pool=frame_seed_pool();
    if(c->dma_active || !fp_take_many(pool,FRAME_SEED_NVME_OWNER,FRAME_SEED_NVME_FRAMES,c->leases))
        return 0;
    for(unsigned i=0;i<FRAME_SEED_NVME_FRAMES;i++) {
        c->tokens[i]=fp_dma_pin(pool,c->leases[i]);
        if(!c->tokens[i]) eidolon_park();
    }
    asq=(volatile struct submission *)(void *)fp_physical(pool,c->leases[0].index);
    acq=(volatile struct completion *)(void *)fp_physical(pool,c->leases[1].index);
    iosq=(volatile struct submission *)(void *)fp_physical(pool,c->leases[2].index);
    iocq=(volatile struct completion *)(void *)fp_physical(pool,c->leases[3].index);
    page=fp_physical(pool,c->leases[4].index);
    c->dma_active=1;
    serial_write("EIDOLON_NVME_FRAMES take pages=5\n");
    return 1;
}
static void dma_hold(struct ctrl *c) {
    if(!c->dma_active || c->dma_quarantined) return;
    fp_pool *pool=frame_seed_pool();
    for(unsigned i=0;i<FRAME_SEED_NVME_FRAMES;i++)
        if(!fp_retire(pool,c->leases[i])) eidolon_park();
    c->dma_quarantined=1;
    fp_usage usage;
    if(!fp_usage_read(pool,FRAME_SEED_NVME_OWNER,&usage) ||
       usage.quarantined!=FRAME_SEED_NVME_FRAMES || usage.dirty) eidolon_park();
    for(unsigned i=0;i<FRAME_SEED_NVME_FRAMES;i++)
        if(fp_scrub_lease(pool,c->leases[i])) eidolon_park();
    serial_write("EIDOLON_NVME_FRAMES quarantined pages=5\n");
#ifdef EIDOLON_NVME_RESET_FIXTURE
    fp_lease replacement;
    if(fp_take(pool,FRAME_SEED_NVME_OWNER,&replacement)) eidolon_park();
    serial_write("EIDOLON_NVME_FRAMES blocked-before-reset\n");
#endif
}
/* A successful controller disable and ready-clear must precede this.
   Clearing PCI bus mastering alone never calls this routine. */
static void dma_return(struct ctrl *c) {
    if(!c->dma_active) return;
    fp_pool *pool=frame_seed_pool();
    for(unsigned i=0;i<FRAME_SEED_NVME_FRAMES;i++) {
        if(!fp_dma_done(pool,c->leases[i],c->tokens[i]) ||
           (!c->dma_quarantined && !fp_retire(pool,c->leases[i]))) eidolon_park();
    }
    if(!fp_scrub_many(pool,FRAME_SEED_NVME_OWNER,c->leases,FRAME_SEED_NVME_FRAMES))
        eidolon_park();
    c->dma_active=c->dma_quarantined=0;
    asq=iosq=0; acq=iocq=0; page=0;
    serial_write("EIDOLON_NVME_FRAMES returned-after-disable pages=5\n");
}
#endif
static int ownership_lost(struct ctrl *c) {
    c->state=CTRL_UNCERTAIN;
#ifdef EIDOLON_NVME_FRAME_LEASES
    dma_hold(c);
#endif
    serial_write("EIDOLON_NVME_UNCERTAIN controller quarantined\n");
    return 0;
}
static int controller_active(const struct ctrl *c) {
    return c->state==CTRL_USABLE || c->state==CTRL_RECOVERING;
}
static int quiesce(const struct ctrl *c) {
    uint32_t cc=rd(c,CC);
    if(cc==UINT32_MAX) return 0;
#if EIDOLON_NVME_RESET_FIXTURE == 3
    /* Test only: withhold the disable during recovery. Poll the real RDY
       register, but never clear the queues or reuse the bounce page. */
    if(c->test_flushes!=2)
#endif
        wr(c,CC,cc&~1u);
    if(!ready(c,0) || (rd(c,CC)&1u)) return 0;
    fence();
    return 1;
}
static int transfer(struct ctrl *c,struct queue *q,unsigned op,uint32_t ns,uint64_t prp,
                    uint32_t dw10,uint32_t dw11,uint32_t dw12) {
    if(!controller_active(c)) return 0;
    if((rd(c,CSTS)&3)!=1) return ownership_lost(c);
    volatile struct submission *s=&q->sq[q->tail];
    const uint16_t cid=(uint16_t)++c->cid;
    for (unsigned i=0;i<16;++i) s->d[i]=0;
    s->d[0]=op|((uint32_t)cid<<16);
    s->d[1]=ns;
    s->d[6]=(uint32_t)prp; s->d[7]=(uint32_t)(prp>>32);
    s->d[10]=dw10; s->d[11]=dw11; s->d[12]=dw12;
    fence();
    if (++q->tail==c->depth) q->tail=0;
    wr(c,DBS+c->stride*2*q->qid,q->tail);
#ifdef EIDOLON_NVME_RESET_FIXTURE
#if EIDOLON_NVME_RESET_FIXTURE == 2 || EIDOLON_NVME_RESET_FIXTURE == 4
    const unsigned late=1;
#else
    const unsigned late=0;
#endif
    int drop=0;
    if(q->qid==1 && op==0) {
        ++c->test_flushes;
        drop=c->test_flushes==(late?3u:2u);
    }
    if(drop && !late) {
        serial_write("EIDOLON_NVME_FIXTURE prepare-completion-unobserved\n");
        return ownership_lost(c);
    }
#endif
    volatile const struct completion *comp=&q->cq[q->head];
    for (unsigned i=0;i<10000000;++i) {
        if ((rd(c,CSTS)&3)!=1) return ownership_lost(c);
        unsigned sts=comp->status;
        if ((sts&1)!=q->phase) { pause(); continue; }
        fence();
        if (comp->sqid!=q->qid || comp->head!=q->tail || comp->cid!=cid) return ownership_lost(c);
#ifdef EIDOLON_NVME_RESET_FIXTURE
        if(drop && !(sts&0x0ffe)) {
            serial_write("EIDOLON_NVME_FIXTURE publication-completion-withheld\n");
            return ownership_lost(c);
        }
#endif
        if (++q->head==c->depth) { q->head=0; q->phase^=1; }
        wr(c,DBS+c->stride*(2*q->qid+1),q->head);
        fence();
        if (sts&0x0ffe) {
            serial_write("EIDOLON_NVME_COMMAND_ERROR opcode="); serial_hex_width(op,2);
            serial_write(" status="); serial_hex_width(sts,4); serial_write("\n");
            return 0;
        }
        return 1;
    }
    return ownership_lost(c);
}
static int identify(struct ctrl *c,uint32_t ns,unsigned cns) {
    if(!controller_active(c)) return 0;
    volatile uint8_t *p=page;
    for (unsigned i=0;i<PAGE;++i) p[i]=0;
    return transfer(c,&c->admin,6,ns,(uintptr_t)page,cns,0,0);
}
#if !defined(EIDOLON_NATIVE_FS) || defined(EIDOLON_BOOTFS)
static int disk_io(void *arg,uint32_t op,uint64_t sector) {
    struct ctrl *c=arg;
    if (c->state!=CTRL_USABLE || !c->nsid || sector>=c->sectors) return 0;
    switch (op) {
    case TXN_IN:
        if (!transfer(c,&c->io,2,c->nsid,(uintptr_t)page,(uint32_t)sector,(uint32_t)(sector>>32),0)) return 0;
        for(unsigned i=0;i<PAGE;i++) media_page[i]=page[i];
        ++c->reads; return 1;
    case TXN_OUT:
        if (c->readonly || !sector) return 0;
        for(unsigned i=0;i<PAGE;i++) page[i]=media_page[i];
        if (!transfer(c,&c->io,1,c->nsid,(uintptr_t)page,(uint32_t)sector,(uint32_t)(sector>>32),0)) return 0;
        ++c->writes; return 1;
    case TXN_FLUSH:
        if (!transfer(c,&c->io,0,c->nsid,0,0,0,0)) return 0;
        ++c->flushes; return 1;
    default: return 0;
    }
}
#endif
/* Caller has proved controller disable/ready-clear before touching DMA. */
static int queue_up(struct ctrl *c) {
    const uint64_t cap=rd(c,CAP)|((uint64_t)rd(c,CAP+4)<<32);
    unsigned dstrd=(unsigned)(cap>>32)&15u, max=(unsigned)(cap&0xffffu)+1u;
    if (max<2 || !(cap&(UINT64_C(1)<<37)) || ((cap>>48)&15u) || dstrd>6) return 0;
#ifdef EIDOLON_NVME_FRAME_LEASES
    if(!dma_take(c)) return 0;
#endif
    c->stride=4u<<dstrd; c->depth=max<DEPTH?max:DEPTH;
    c->admin=(struct queue){asq,acq,0,0,0,1};
    c->io=(struct queue){iosq,iocq,1,0,0,1};
    for (unsigned i=0;i<DEPTH;++i) {
        for (unsigned j=0;j<16;++j) asq[i].d[j]=iosq[i].d[j]=0;
        acq[i]=(struct completion){0};
        iocq[i]=(struct completion){0};
    }
    c->cid=0;
    unsigned qsize=c->depth-1;
    wr(c,0x0c,UINT32_MAX); /* mask interrupts: use polled completions */
    wr(c,AQA,qsize|(qsize<<16));
    wr64(c,ASQ,(uintptr_t)asq); wr64(c,ACQ,(uintptr_t)acq);
    fence();
    wr(c,CC,1u|(6u<<16)|(4u<<20));
    if (!ready(c,1) || !identify(c,0,1) || (page[512]&15u)!=6 || (page[513]&15u)!=4)
        return 0;
    if (!transfer(c,&c->admin,9,0,0,7,0,0)) return 0; /* request one I/O queue pair */
    const uint32_t cmd=(qsize<<16)|1u;
    return transfer(c,&c->admin,5,0,(uintptr_t)iocq,cmd,1,0) &&
           transfer(c,&c->admin,1,0,(uintptr_t)iosq,cmd,(1u<<16)|1u,0);
}

#ifdef EIDOLON_NATIVE_FS
struct volume { struct ctrl *c; uint64_t blocks; unsigned scale; uint32_t nsid; };
static int fs_sector(struct volume *v,uint64_t block,unsigned op) {
    if(block>=v->blocks) return 0;
    uint64_t lba=block*v->scale;
    return transfer(v->c,&v->c->io,op,v->nsid,(uintptr_t)page,
                    (uint32_t)lba,(uint32_t)(lba>>32),v->scale-1);
}
static int fs_read(void *ctx,uint64_t block,void *out) {
    struct volume *v=ctx;
    if(v->c->state!=CTRL_USABLE || !fs_sector(v,block,2)) return 0;
    uint8_t *p=out;
    for(unsigned i=0;i<PAGE;i++) p[i]=page[i];
    return 1;
}
static int fs_write(void *ctx,uint64_t block,const void *in) {
    const struct volume *v=ctx;
    if(v->c->state!=CTRL_USABLE || v->c->readonly || block>=v->blocks) return 0;
    const uint8_t *p=in;
    for(unsigned i=0;i<PAGE;i++) page[i]=p[i];
    return fs_sector(ctx,block,1);
}
static int fs_flush(void *ctx) {
    struct ctrl *c=((struct volume *)ctx)->c;
    if(c->state!=CTRL_USABLE || c->readonly) return 0;
    return transfer(c,&c->io,0,((struct volume *)ctx)->nsid,0,0,0,0);
}
/* Integration images bind a known fixture UUID. The controller slot and
 * namespace ID are only discovery details, never the volume identity. */
static uint64_t le(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static int find_fs(struct ctrl *c,struct volume *v) {
    uint32_t ids[8],chosen=0;
    struct volume found={c,0,0,0};
    unsigned ro=0;
    if(!identify(c,0,2) || le(page+sizeof(ids),4)) return 0;
    for(unsigned i=0;i<8;i++) ids[i]=(uint32_t)le(page+4*i,4);
    for(unsigned i=0;i<8 && ids[i];i++) {
        const uint32_t ns=ids[i];
        if(ns==UINT32_MAX || (i && ns<=ids[i-1]) || !identify(c,ns,0)) return 0;
        unsigned fmt=page[26]&15u,readonly=page[99]&1u;
        if(fmt>page[25] || (page[26]&0x70) || (page[29]&7u)) continue;
        unsigned lbaf=(unsigned)le(page+128+4*fmt,4);
        if(lbaf&0xffffu) continue;
        unsigned lbads=(lbaf>>16)&255u;
        if(lbads!=9 && lbads!=12) continue;
        unsigned scale=1u<<(12-lbads);
        uint64_t sectors=le(page,8);
        if(sectors%scale || sectors/scale<=EFS_FIRST_DATA+1) continue;
        struct volume candidate={c,sectors/scale,scale,ns};
        c->nsid=ns;
        if(!fs_sector(&candidate,0,2)) return 0;
        if(!efs_media_uuid(page,fixture_id)) {
            if(!fs_sector(&candidate,candidate.blocks-1,2)) return 0;
            if(!efs_media_uuid(page,fixture_id)) continue;
        }
        if(chosen) return 0;
        found=candidate; chosen=ns; ro=readonly;
    }
    if(!chosen) return 0;
    c->nsid=chosen; c->readonly=ro; *v=found;
    return 1;
}
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
int nvme_volume_needs_recovery(const efs_device *d) {
    return d->read==fs_read && ((const struct volume *)d->ctx)->c->state!=CTRL_USABLE;
}
static int same_pci_function(const struct ctrl *c) {
    uint32_t id=q35_pci_read32(c->address,0);
#if EIDOLON_NVME_RESET_FIXTURE == 6
    /* Model failed revalidation of the original PCI function. */
    id^=1u;
#endif
    return id!=UINT32_MAX && id==c->pci_id &&
           q35_pci_read32(c->address,8)==c->pci_class &&
           pci_bar(c->address)==c->bar;
}
static int same_volume(struct ctrl *c,const struct volume *bound,
                       struct volume *found,unsigned readonly) {
    if(!find_fs(c,found)) return 0;
#if EIDOLON_NVME_RESET_FIXTURE == 5
    /* Model a namespace returning a different capacity after reset. */
    ++found->blocks;
#endif
    return found->blocks==bound->blocks && found->scale==bound->scale &&
           c->readonly==readonly;
}
int nvme_volume_recover(const efs_device *d) {
    if(d->read!=fs_read) return 1;
    struct volume *bound=d->ctx;
    struct ctrl *c=bound->c;
    if(c->state==CTRL_USABLE) return 1;
    if(c->state!=CTRL_UNCERTAIN) return 0;
    unsigned readonly=c->readonly;
    struct volume found;
    c->state=CTRL_RECOVERING;
    serial_write("EIDOLON_NVME_RESET begin\n");
    const char *failure=0;
    const uint32_t command=q35_pci_read32(c->address,4);
    if(command==UINT32_MAX || (command&6u)!=6u || !same_pci_function(c))
        failure="pci";
    else if(!quiesce(c)) failure="disable";
    else {
#ifdef EIDOLON_NVME_FRAME_LEASES
        dma_return(c);
#endif
        if(!queue_up(c)) failure="queues";
        else if(!same_volume(c,bound,&found,readonly)) failure="volume";
    }
    if(failure) {
        c->state=CTRL_OFFLINE;
#ifdef EIDOLON_NVME_FRAME_LEASES
        dma_hold(c);
#endif
        /* Best effort: stop bus mastering, without treating that write as
           proof that outstanding DMA has drained. DMA buffers stay held. */
        if(same_pci_function(c)) {
            uint32_t command=q35_pci_read32(c->address,4);
            if(command!=UINT32_MAX) q35_pci_write_command(c->address,(uint16_t)command&~4u);
        }
        serial_write("EIDOLON_NVME_RESET offline stage="); serial_write(failure); serial_write("\n");
        return 0;
    }
    *bound=found;
    c->state=CTRL_USABLE;
    serial_write("EIDOLON_NVME_RESET ready\n");
    return 1;
}
#endif
#endif
#if !defined(EIDOLON_NATIVE_FS) || defined(EIDOLON_BOOTFS)
static int find_media(struct ctrl *c) {
    uint32_t ns[8], chosen=0;
    unsigned ro=0;
    if (!identify(c,0,2) || tw_read32(page+sizeof(ns))) return 0;
    for (unsigned i=0;i<8;++i) ns[i]=tw_read32(page+4*i);
    for (unsigned i=0;i<8 && ns[i];++i) {
        if (ns[i]==UINT32_MAX || (i && ns[i]<=ns[i-1])) return 0;
        if (!identify(c,ns[i],0)) return 0;
        unsigned fmt=page[26]&15u;
        if (fmt>page[25] || (page[26]&0x70) || (page[29]&7u)) continue;
        const uint32_t format=tw_read32(page+128+4*fmt);
        if ((format&0xffffu) || ((format>>16)&255u)!=9 || tw_read64(page)!=TW_SECTORS)
            continue;
        unsigned candidate_ro=page[99]&1u;
        c->nsid=ns[i]; c->sectors=TW_SECTORS;
        if (!disk_io(c,TXN_IN,0)) return 0;
        if (tw_tagged(page)) {
            if (chosen) return 0;
            chosen=ns[i]; ro=candidate_ro;
        }
    }
    c->nsid=chosen; c->readonly=ro;
    return chosen!=0;
}
#endif
void nvme_fixture(const pci_function *f,const struct trial_options *o) {
    pci_address a=f->address;
    uint64_t bar=pci_bar(a);
#ifdef EIDOLON_NATIVE_FS
    (void)o;
#else
    if (!o || o->magic!=TW_OPTIONS_MAGIC) {
        serial_write("EIDOLON_NVME_FAIL options\n"); return;
    }
#endif
    if (bar<0x80000000u || bar>UINT64_C(0x00007fffffffe000) || (bar&0x1fffu)) {
        serial_write("EIDOLON_NVME_FAIL pci bar="); serial_hex(bar); serial_write("\n"); return;
    }
#ifdef EIDOLON_NVME_FRAME_LEASES
    struct ctrl c;
    gu_zero_bytes(&c,sizeof(c));
    c.bar=(uintptr_t)bar; c.address=a; c.state=CTRL_RECOVERING;
#else
    struct ctrl c={.bar=(uintptr_t)bar,.address=a,.state=CTRL_RECOVERING};
#endif
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
    c.pci_id=q35_pci_read32(a,0);
    c.pci_class=q35_pci_read32(a,8);
#endif
    uint16_t command=(uint16_t)q35_pci_read32(a,4);
    q35_pci_write_command(a,command|0x406u);
#ifdef EIDOLON_NATIVE_FS
    struct volume v;
    if(!quiesce(&c) || !queue_up(&c) || !find_fs(&c,&v))
        serial_write("EIDOLON_NVME_FAIL filesystem volume\n");
    else {
        c.state=CTRL_USABLE;
        serial_write("EIDOLON_FS_NVME ns="); serial_hex_width(c.nsid,8);
        serial_write(" sector="); serial_hex_width(PAGE/v.scale,4); serial_write("\n");
        const efs_device dev={&v,v.blocks,fs_read,c.readonly?0:fs_write,c.readonly?0:fs_flush};
#ifdef EIDOLON_BOOTFS
        if(!find_media(&c) || v.nsid==c.nsid || !o || o->magic!=TW_OPTIONS_MAGIC)
            serial_write("EIDOLON_NVME_FAIL boot filesystem pairing\n");
        else {
            const txn_fixture boot={&c,media_page,disk_io,c.readonly};
            bootfs_run(&boot,dev,fixture_id,o);
        }
#else
        efs_fixture(dev,fixture_id);
#endif
    }
#else
    if (!quiesce(&c) || !queue_up(&c)) serial_write("EIDOLON_NVME_FAIL admin\n");
    else {
        c.state=CTRL_USABLE;
        if (!find_media(&c)) serial_write("EIDOLON_NVME_FAIL namespace\n");
        else {
            serial_write("EIDOLON_NVME_NATIVE_READY ns="); serial_hex_width(c.nsid,8);
            serial_write(" depth="); serial_hex_width(c.depth,4);
            serial_write(" stride="); serial_hex_width(c.stride,4); serial_write("\n");
            const txn_fixture fixture={&c,media_page,disk_io,c.readonly};
            generation_run(&fixture,o);
            serial_write("EIDOLON_NVME_COUNTS read="); serial_hex_width(c.reads,8);
            serial_write(" write="); serial_hex_width(c.writes,8);
            serial_write(" flush="); serial_hex_width(c.flushes,8); serial_write("\n");
        }
    }
#endif
    if (quiesce(&c)) {
#ifdef EIDOLON_NVME_FRAME_LEASES
        dma_return(&c);
#endif
        q35_pci_write_command(a,command);
    } else {
#ifdef EIDOLON_NVME_FRAME_LEASES
        dma_hold(&c);
#endif
        q35_pci_write_command(a,command&~4u);
        serial_write("EIDOLON_NVME_FAIL quiesce\n");
    }
    serial_write("EIDOLON_BLOCK_DONE operation=nvme-trial\n");
}
