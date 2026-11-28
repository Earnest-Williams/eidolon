#include "board_pci.h"
#include "fdt.h"
#include "peripheral.h"

static uint64_t be64(const uint8_t *p) { return ((uint64_t)av_be32(p)<<32)|av_be32(p+4); }
static uint64_t func(uint64_t base,unsigned i) { return base+((uint64_t)i<<12); }
static unsigned vendor(uint64_t a) { return av_rd(a,2); }
static int present(uint64_t a) { unsigned v=vendor(a); return v && v!=0xffff; }

static int claim(uint64_t cfg,uint64_t low,uint64_t high,unsigned kind) {
    uint32_t save[6], programmed[6];
    struct av_pci_bar bars[6]={{0,0}};
    unsigned cmd=av_rd(cfg+4,2);
    for (unsigned i=0;i<6;++i) save[i]=programmed[i]=av_rd(cfg+0x10+4*i,4);
    for (unsigned i=0;i<6;++i) {
        uint64_t at=cfg+0x10+4*i;
        if (save[i]&1) {
            if (save[i]&~3u) goto refuse;
            continue;
        }
        const int wide=(save[i]&6)==4;
        if ((save[i]&6) && !wide) goto refuse;
        if ((save[i]&~15u) || (wide && (i==5 || save[i+1]))) goto refuse;
        av_wr(at,4,UINT32_MAX);
        if (wide) av_wr(at+4,4,UINT32_MAX);
        av_fence();
        uint64_t mask=av_rd(at,4)&~15u;
        if (wide) mask|=(uint64_t)av_rd(at+4,4)<<32;
        av_wr(at,4,save[i]);
        if (wide) av_wr(at+4,4,save[i+1]);
        if (!mask) {
            if (wide) goto refuse;
            continue;
        }
        uint64_t n=wide ? 0u-mask : (uint32_t)(0u-(uint32_t)mask);
        if (!n || (n&(n-1)) || n>high-low) goto refuse;
        uint64_t at_bus=(low+n-1)&~(n-1);
        if (at_bus>=high || n>high-at_bus) goto refuse;
        programmed[i]=(uint32_t)at_bus|(save[i]&15u);
        bars[i]=(struct av_pci_bar){at_bus,n};
        low=at_bus+n;
        if (wide) ++i;
    }
    if (kind==0 && (!bars[0].address || bars[0].size<0x1000)) goto refuse;
    for (unsigned i=0;i<6;++i) if (bars[i].address) {
        av_wr(cfg+0x10+4*i,4,programmed[i]);
        av_dtag("B-bar",cfg); av_dnum(i); av_dnum(bars[i].address); av_dnum(bars[i].size); av_dend();
    }
    av_fence();
    for (unsigned i=0;i<6;++i)
        if (bars[i].address && av_rd(cfg+0x10+4*i,4)!=programmed[i]) goto restore;
    /* Keep INTx disabled. No I/O decode, MSI programming or bridges. */
    av_wr(cfg+4,2,cmd|0x406u); av_fence();
    int stopped=kind ? av_attach_virtpci(cfg,kind,bars) : av_xhci(cfg,bars[0].address,bars[0].size);
    av_wr(cfg+4,2,cmd); av_fence();
    if (!stopped) {
        av_dtag("B-quarantine",cfg); av_dend();
        return 0;
    }
restore:
    for (unsigned i=0;i<6;++i) if (bars[i].address) av_wr(cfg+0x10+4*i,4,save[i]);
    av_fence();
    return 1;
refuse:
    av_dtag("B-refuse",cfg); av_dnum(2); av_dend();
    return 1;
}

void av_pci_trials(uint64_t cfg,uint64_t span,const uint8_t *r,unsigned n) {
    /* Standalone QEMU virt board contract, with an untranslated 32-bit
     * non-prefetchable window and no already active DMA or memory decoding. */
    if (cfg%0x100000 || span<0x100000 ||
        !((cfg==UINT64_C(0x4010000000) && span==0x10000000) ||
          (cfg==UINT64_C(0x3f000000) && span==0x1000000)) || !r || n%28) return;
    uint64_t low=0, high=0;
    for (unsigned i=0;i<n;i+=28) {
        const uint8_t *p=r+i;
        if (av_be32(p)!=0x02000000) continue;
        uint64_t bus=be64(p+4), cpu=be64(p+12), len=be64(p+20);
        if (low || bus!=cpu || cpu!=0x10000000 || !len || len>0x2eff0000) return;
        low=cpu; high=cpu+len;
    }
    if (!low) return;
    for (unsigned i=0;i<256;++i) {
        uint64_t a=func(cfg,i);
        if (!present(a)) continue;
        unsigned cls=av_rd(a+8,4)>>8;
        if (cls==0x060000) continue; /* root host bridge has no endpoint BARs */
        if ((av_rd(a+4,2)&7) || ((av_rd(a+0xe,1)&127)==1 && (av_rd(a+0x18,4)&0xff00))) {
            av_dtag("B-refuse",a); av_dnum(1); av_dend(); return;
        }
    }
    for (unsigned i=0;i<256;++i) {
        uint64_t a=func(cfg,i);
        if (!present(a) || (av_rd(a+0xe,1)&127)) continue;
        unsigned cls=av_rd(a+8,4)>>8, v=vendor(a), d=av_rd(a+2,2), kind=0;
        if (v==0x1af4 && (d==0x1042 || d==0x1044) && (av_rd(a+6,2)&16)) kind=d-0x1040;
        else if (cls!=0x0c0330) continue;
        if (!claim(a,low,high,kind)) break;
    }
}
