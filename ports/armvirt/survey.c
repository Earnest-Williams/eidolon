#include "fdt.h"
#include "peripheral.h"
#include "board_pci.h"

/* The QEMU virt direct-boot contract fixes the early PL011 console. All
 * surveyed addresses below are taken from the machine's own verified FDT. */
#define UART UINT64_C(0x09000000)
static uint32_t read32(uint64_t a) { return *(volatile const uint32_t *)(uintptr_t)a; }
static void write32(uint64_t a,uint32_t v) { *(volatile uint32_t *)(uintptr_t)a=v; }
static void barrier(void) { __asm__ volatile("dsb sy" ::: "memory"); }
static void put(char c) {
    while (read32(UART+0x18)&32u) {}
    *(volatile uint32_t *)(uintptr_t)UART=(unsigned char)c;
}
static void say(const char *s) { while (*s) put(*s++); }
static void hx(uint64_t x,unsigned n) {
    for (unsigned i=n;i;--i) put("0123456789abcdef"[(x>>(4u*(i-1)))&15]);
}
static void sp(void) { put(' '); }
static void nl(void) { put('\n'); }
void av_dtag(const char *tag,uint64_t a) { say(tag); sp(); hx(a,16); }
void av_dnum(uint64_t n) { sp(); hx(n,16); }
void av_dend(void) { nl(); }
static int eq(const char *a,const char *b) {
    for (;*a && *a==*b;++a,++b) {}
    return *a==*b;
}
static int list_has(const uint8_t *b,uint32_t n,const char *s) {
    while (n) {
        uint32_t k=0;
        while (k<n && b[k]) ++k;
        if (k==n) return 0;
        if (eq((const char *)b,s)) return 1;
        n-=k+1; b+=k+1;
    }
    return 0;
}
static uint64_t cells(const uint8_t *p,unsigned n) {
    return n==2 ? ((uint64_t)av_be32(p)<<32)|av_be32(p+4) : n ? av_be32(p) : 0;
}

static void virtio(uint64_t a,uint64_t size) {
    if (size<16 || a%4 || a>UINT64_MAX-16) return;
    uint32_t magic=read32(a), v=0, id=0, vendor=0;
    if (magic==UINT32_C(0x74726976)) {
        v=read32(a+4); id=read32(a+8); vendor=read32(a+12);
    }
    say("V "); hx(a,16); sp(); hx(magic,8); sp(); hx(v,8); sp(); hx(id,8); sp(); hx(vendor,8); nl();
    /* Do not touch owned devices or negotiate driver features. On a fresh
     * idle endpoint select the advertised words, then restore word zero. */
    if (id && (v==1 || v==2) && size>=0x74 && a<=UINT64_MAX-0x74 && read32(a+0x70)==0) {
        write32(a+0x14,0); barrier();
        uint32_t lo=read32(a+0x10), hi=0;
        if (v==2) { write32(a+0x14,1); barrier(); hi=read32(a+0x10); }
        write32(a+0x14,0); barrier();
        say("W "); hx(a,16); sp(); hx(hi,8); hx(lo,8); nl();
    }
}
static unsigned char bus_seen[256];
static void bdf(unsigned bus,unsigned d,unsigned f) {
    hx(bus,2); put(':'); hx(d,2); put('.'); hx(f,1);
}
static void pcicaps(uint64_t a,unsigned bus,unsigned d,unsigned f,unsigned hdr) {
    if ((hdr&127u)>1 || !(read32(a+4)&(1u<<20))) return;
    unsigned off=read32(a+0x34)&255u;
    uint64_t seen=0;
    unsigned exp=0;
    while (off>=0x40 && off<=0xfc && !(off&3u) && !(seen&(UINT64_C(1)<<(off/4)))) {
        seen|=UINT64_C(1)<<(off/4);
        uint32_t h=read32(a+off); unsigned id=h&255u;
        if (id==0xff || !id) break;
        say("A "); bdf(bus,d,f); sp(); hx(off,3); sp(); hx(id,4); sp(); hx(h&0xffffu,8); nl();
        exp|=(id==0x10); off=(h>>8)&255u;
    }
    if (!exp) return;
    off=0x100;
    /* Extended config capability pointers must advance by an aligned DWORD. */
    for (unsigned step=0;step<256 && off>=0x100 && off<=0xffc && !(off&3u);++step) {
        uint32_t h=read32(a+off);
        if (!(h&0xffffu) || (h&0xffffu)==0xffff) break;
        say("A "); bdf(bus,d,f); sp(); hx(off,3); sp(); hx(h&0xffffu,4); sp(); hx(h,8); nl();
        unsigned next=h>>20; if (next<=off) break;
        off=next;
    }
}
static void pci(uint64_t base,uint64_t span,unsigned first,unsigned last,unsigned nesting) {
    if (nesting>16 || first>last || last>255 || base%0x100000 ||
        span<((uint64_t)last+1)*0x100000 || base>UINT64_MAX-span || bus_seen[first]) return;
    bus_seen[first]=1;
    for (unsigned d=0;d<32;++d) {
        unsigned count=1;
        for (unsigned f=0;f<count;++f) {
            uint64_t a=base+((uint64_t)first<<20)+(d<<15)+(f<<12);
            uint32_t id=read32(a);
            if ((id&0xffff)==0xffff || (id&0xffff)==0) continue;
            uint32_t cl=read32(a+8), hdr=(read32(a+12)>>16)&255u;
            if (!f && (hdr&128u)) count=8;
            say("I "); bdf(first,d,f);
            sp(); hx(id&0xffff,4); sp(); hx(id>>16,4); sp(); hx(cl,8); sp(); hx(hdr,2); nl();
            pcicaps(a,first,d,f,hdr);
            if ((hdr&127u)==1) {
                const uint32_t buses=read32(a+0x18);
                const unsigned secondary=(buses>>8)&255u, end=(buses>>16)&255u;
                if (secondary>first && end<=last) pci(base,span,secondary,end,nesting+1);
            }
        }
    }
}

struct endpoint { uint32_t present,parent,type,line,flags; };
static struct endpoint candidates[32];
static unsigned drivers,virt_board,root_dma,root_bad;
static uint32_t root_irq,gic_irq;
static uint64_t pci_cfg,pci_span;
static const uint8_t *pci_ranges;
static unsigned pci_ranges_n,pci_hosts;
int av_usb_class_enabled;
static int driver_opt_in(const uint8_t *p,uint32_t n,const char *opt,unsigned len) {
    if (!n || p[n-1]) return 0;
    for (unsigned i=0;i<n-1;++i) if (!p[i]) return 0;
    for (unsigned i=0;i<n-1;) {
        unsigned j=i;
        while (j<n-1 && p[j]!=' ') ++j;
        if (j-i==len) {
            unsigned k=0;
            while (k<len && p[i+k]==(uint8_t)opt[k]) ++k;
            if (k==len) return 1;
        }
        i=j+1;
    }
    return 0;
}
struct node {
    const char *name;
    const uint8_t *reg,*comp,*bus,*status;
    uint32_t regn,compn,busn,statusn;
    const uint8_t *irq,*ranges;
    uint32_t irqn,phandle,parent,rangesn;
    unsigned coherent,bad;
};
struct walk { struct node stack[32]; unsigned d,a,s; };
static struct walk inventory;
static int event(void *v,enum av_event e,const char *name,const uint8_t *data,uint32_t n) {
    struct walk *w=v;
    if (e==AV_RESERVE) {
        say("R "); hx(cells(data,2),16); sp(); hx(cells(data+8,2),16); nl(); return 1;
    }
    if (e==AV_BEGIN) {
        w->stack[w->d++]=(struct node){.name=name};
        say("N "); say(*name?name:"/"); nl(); return 1;
    }
    struct node *p=&w->stack[w->d-1];
    if (e==AV_PROP) {
        if (w->d==1 && n==4 && eq(name,"#address-cells")) w->a=av_be32(data);
        if (w->d==1 && n==4 && eq(name,"#size-cells")) w->s=av_be32(data);
        if (eq(name,"reg")) { p->reg=data; p->regn=n; }
        if (eq(name,"compatible")) { p->comp=data; p->compn=n; }
        if (eq(name,"bus-range")) { p->bus=data; p->busn=n; }
        if (eq(name,"status")) { p->status=data; p->statusn=n; }
        if (w->d==2 && eq(p->name,"chosen") && eq(name,"bootargs")) {
            drivers=driver_opt_in(data,n,"eidolon.drivers=on",sizeof("eidolon.drivers=on")-1);
            av_usb_class_enabled=driver_opt_in(data,n,"eidolon.usb=on",sizeof("eidolon.usb=on")-1);
        }
        if (eq(name,"dma-coherent") && !n) p->coherent=1;
        if (eq(name,"iommus") || eq(name,"iommu-map") || eq(name,"dma-ranges") ||
            eq(name,"dma-noncoherent") || eq(name,"interrupts-extended")) p->bad=1;
        if (eq(name,"interrupt-parent")) {
            if (n==4) p->parent=av_be32(data); else p->bad=1;
        }
        if (eq(name,"ranges")) { p->ranges=data; p->rangesn=n; }
        if (eq(name,"interrupts")) { p->irq=data; p->irqn=n; }
        if (eq(name,"phandle") && n==4) p->phandle=av_be32(data);
        say("P "); say(name); sp(); hx(n,8); sp();
        /* Record existence/size, never entropy contents. */
        if (w->d==2 && eq(p->name,"chosen") &&
            (eq(name,"rng-seed") || eq(name,"kaslr-seed"))) put('-');
        else for (uint32_t i=0;i<n;++i) hx(data[i],2);
        nl(); return 1;
    }
    if (w->d==2 && w->a>=1 && w->a<=2 && w->s>=1 && w->s<=2 && p->reg &&
        p->regn>=4*(w->a+w->s) && p->regn%(4*(w->a+w->s))==0 && (!p->status || list_has(p->status,p->statusn,"okay"))) {
        const uint64_t addr=cells(p->reg,w->a), size=cells(p->reg+4*w->a,w->s);
        if (list_has(p->comp,p->compn,"virtio,mmio")) {
            virtio(addr,size);
            if (addr>=0x0a000000 && addr<0x0a004000 && !(addr&0x1ff)) {
                struct endpoint *x=&candidates[(addr-0x0a000000)/0x200];
                unsigned ok=!x->present && size==0x200 && p->regn==4*(w->a+w->s) &&
                            p->irqn==12 && !p->bad;
                *x=(struct endpoint){.present=2};
                if (ok) {
                    x->present=1; x->parent=p->parent;
                    x->type=av_be32(p->irq); x->line=av_be32(p->irq+4); x->flags=av_be32(p->irq+8);
                }
            }
        }
        if ((list_has(p->comp,p->compn,"arm,gic-v3") ||
             list_has(p->comp,p->compn,"arm,cortex-a15-gic")) &&
             !(addr%4) && size>=12 && addr<=UINT64_MAX-12) {
            gic_irq=p->phandle;
            say("G "); hx(addr,16); sp(); hx(read32(addr+4),8); sp(); hx(read32(addr+8),8); nl();
        }
        if (p->busn==8 && list_has(p->comp,p->compn,"pci-host-ecam-generic")) {
            unsigned first=av_be32(p->bus), last=av_be32(p->bus+4);
            /* QEMU virt exposes bus zero at window zero; no bus programming. */
            if (!first) {
                pci(addr,size,first,last,0);
                ++pci_hosts;
                if (p->coherent && !p->bad && p->regn==4*(w->a+w->s)) {
                    pci_cfg=addr; pci_span=size; pci_ranges=p->ranges; pci_ranges_n=p->rangesn;
                }
            }
        }
    }
    if (w->d==1) {
        virt_board=list_has(p->comp,p->compn,"linux,dummy-virt");
        root_dma=p->coherent; root_bad=p->bad; root_irq=p->parent;
    }
    --w->d;
    say("E"); nl(); return 1;
}

#define MRS(r) ({ uint64_t v; __asm__ volatile("mrs %0," #r : "=r"(v)); v; })
static void cpu_value(const char *n,uint64_t x) { say("C "); say(n); sp(); hx(x,16); nl(); }
static void cpu_field(const char *n,uint64_t x,unsigned shift) {
    say("F "); say(n); sp(); hx((x>>shift)&15u,1); nl();
}
static void cpu(void) {
    uint64_t p0=MRS(ID_AA64PFR0_EL1),p1=MRS(ID_AA64PFR1_EL1);
    uint64_t i0=MRS(ID_AA64ISAR0_EL1),i1=MRS(ID_AA64ISAR1_EL1),i2=MRS(S3_0_C0_C6_2);
    uint64_t m0=MRS(ID_AA64MMFR0_EL1),m1=MRS(ID_AA64MMFR1_EL1),m2=MRS(ID_AA64MMFR2_EL1);
    uint64_t d0=MRS(ID_AA64DFR0_EL1);
    cpu_value("MIDR",MRS(MIDR_EL1)); cpu_value("MPIDR",MRS(MPIDR_EL1));
    cpu_value("PFR0",p0); cpu_value("PFR1",p1);
    cpu_value("ISAR0",i0); cpu_value("ISAR1",i1); cpu_value("ISAR2",i2);
    cpu_value("MMFR0",m0); cpu_value("MMFR1",m1); cpu_value("MMFR2",m2);
    cpu_value("DFR0",d0); cpu_value("CTR",MRS(CTR_EL0)); cpu_value("DCZID",MRS(DCZID_EL0));
    cpu_value("CNTFRQ",MRS(CNTFRQ_EL0)); cpu_value("CURRENTEL",MRS(CurrentEL));
    if ((p0>>32)&15u) cpu_value("ZFR0",MRS(S3_0_C0_C4_4));
    if ((p1>>24)&15u) cpu_value("SMFR0",MRS(S3_0_C0_C4_5));
    static const char *const isar0[] = {0,"AES","SHA1","SHA2","CRC32","ATOMICS",0,"RDM",
        "SHA3","SM3","SM4","DOTPROD","FHM","FLAGM","TLB","RNDR"};
    static const char *const isar1[] = {"DPB","APA","API","JSCVT","FCMA","LRCPC","GPA",
        "GPI","FRINTTS","SB","SPECRES","BF16","DGH","I8MM","XS","LS64"};
    for (unsigned i=0;i<16;++i) {
        if (isar0[i]) cpu_field(isar0[i],i0,4*i);
        cpu_field(isar1[i],i1,4*i);
    }
    cpu_field("FP",p0,16); cpu_field("ASIMD",p0,20); cpu_field("GIC",p0,24);
    cpu_field("RAS",p0,28); cpu_field("SVE",p0,32);
    cpu_field("BTI",p1,0); cpu_field("SSBS",p1,4); cpu_field("MTE",p1,8);
    cpu_field("SME",p1,24); cpu_field("CSV2",p0,56); cpu_field("CSV3",p0,60);
    cpu_field("PARANGE",m0,0); cpu_field("VMIDBITS",m1,4); cpu_field("PMUVER",d0,8);
}
void armvirt_main(const uint8_t *dt) {
    write32(UART+0x30,read32(UART+0x30)|0x101u);
    say("EIDOLON_ARMVIRT survey-v1\n");
    /* First pass validates syntax without performing device accesses. */
    if (!av_fdt(dt,2097152,0,0)) { say("EIDOLON_ARMVIRT invalid-fdt\n"); return; }
    cpu();
    inventory.a=2; inventory.s=1;
    if (!av_fdt(dt,2097152,event,&inventory)) return;
    if (drivers && virt_board && root_dma && !root_bad && root_irq && gic_irq) {
        for (unsigned i=0;i<32;++i) {
            const struct endpoint *x=&candidates[i];
            uint32_t irq=x->parent?x->parent:root_irq;
            if (x->present==1 && irq==gic_irq && x->type==0 && x->line<988)
                av_attach(0x0a000000+i*0x200,0x200,irq,x->type,x->line,x->flags);
        }
    }
    if (drivers && virt_board && root_dma && !root_bad && pci_hosts==1 && pci_cfg)
        av_pci_trials(pci_cfg,pci_span,pci_ranges,pci_ranges_n);
    say("EIDOLON_ARMVIRT done\n");
}
