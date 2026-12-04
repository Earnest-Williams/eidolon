#include "usb_keyboard.h"
#include "pci.h"
#include "display.h"
#include "serial.h"

/* QEMU xHCI, coherent identity DMA, single CPU. The bounded command/data
   sequence follows the ARM xHCI trial. Only interrupt-IN stays resident. */
/* REPORTS interrupt TDs stay queued, each with its own report slot in
   report_dma: the controller completes one per key change, in order, with
   no help from the CPU, so keys typed while the kernel is busy wait here
   instead of overflowing the device's few-entry event queue. */
enum { RING=256, PAGE=4096, REPORTS=128, MAXSLOT=32, HALTED=1, CNR=1<<11, FAULT=(1<<2)|(1<<12),
       RUN=1, RESET=2, CCS=1, PED=2, PR=16, PP=1<<9 };
struct trb { uint64_t ptr; uint32_t status,ctl; };
struct erst { uint64_t address; uint32_t size,reserved; };
_Static_assert(sizeof(struct trb)==16 && sizeof(struct erst)==16,"xHCI wire layout");
/* Kernel image pages, always supervisor-only. They never enter the frame
   pool or get repurposed, including when a failed halt leaves DMA uncertain. */
static _Alignas(PAGE) volatile struct trb cmd[RING], event[RING], control[RING], intr_in[RING];
static struct {
    _Alignas(PAGE) uint64_t dcbaa[MAXSLOT+1];
    _Alignas(64) uint32_t input[16*33], output[16*32];
    _Alignas(64) struct erst seg;
} dma;
_Static_assert(sizeof(dma)==2*PAGE,"dedicated controller context pages");
_Static_assert(REPORTS*USB_BOOT_REPORT<=PAGE && REPORTS<RING-1,"queued report slots");
static _Alignas(PAGE) volatile uint8_t data[PAGE], report_dma[PAGE];

static struct {
    pci_address pci;
    uint64_t base,op,intr,door;
    unsigned ci,ei,ti,cycle,stride,slots,port,slot,dci,ii,ic,head,active,quarantine;
    uint64_t td[REPORTS]; /* the TRB queued for each report slot */
} hc;
static const char *phase;
static eidolon_display window;
static uintptr_t registers;
static void detail(void) { serial_write("EIDOLON_USB_KEYBOARD_PHASE "); serial_write(phase); serial_write("\n"); }

static uint64_t pa(const volatile void *p) { return (uintptr_t)p; }
static uint32_t rd(uint64_t a) { return *(volatile uint32_t *)(registers+(a-hc.base)); }
static void wr(uint64_t a,uint32_t v) { *(volatile uint32_t *)(registers+(a-hc.base))=v; }
static void ptr(uint64_t a,uint64_t v) { wr(a,(uint32_t)v); wr(a+4,(uint32_t)(v>>32)); }
static void barrier(void) { __asm__ volatile("mfence":::"memory"); }
static uint64_t stamp(void) {
    unsigned l,h;
    __asm__ volatile("rdtsc":"=a"(l),"=d"(h));
    return ((uint64_t)h<<32)|l;
}
static int in_range(uint64_t off,uint64_t need,uint64_t span) { return off<=span && need<=span-off; }
static int available(uint64_t a,uint32_t mask,uint32_t want) {
    const uint64_t start=stamp();
    for(unsigned i=0;i<2000000 && stamp()-start<UINT64_C(1200000000);i++) {
        const uint32_t r=rd(a);
        if(r==UINT32_MAX) return 0;
        if((r&mask)==want) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}
static void trb(volatile struct trb *t,uint64_t p,uint32_t s,uint32_t c) {
    t->ptr=p; t->status=s; barrier(); t->ctl=c; barrier();
}
static int pop(struct trb *r) {
    const volatile struct trb *t=&event[hc.ei];
    const uint32_t c=t->ctl;
    if((c&1u)!=hc.cycle) return 0;
    barrier(); r->ptr=t->ptr; r->status=t->status; r->ctl=c;
    if(++hc.ei==RING) { hc.ei=0; hc.cycle^=1; }
    ptr(hc.intr+24,pa(&event[hc.ei])|8);
    return 1;
}
static unsigned kind(const struct trb *t) { return (t->ctl>>10)&63u; }
static int wait_event(struct trb *r,uint64_t start,unsigned *polls) {
    while(*polls<2000000 && stamp()-start<UINT64_C(1200000000)) {
        ++*polls;
        if(!pop(r)) { __asm__ volatile("pause"); continue; }
        if(kind(r)!=34) return 1; /* skip asynchronous port status changes */
    }
    return 0;
}
static int completion(unsigned type,uint64_t target,struct trb *r) {
    unsigned polls=0;
    return wait_event(r,stamp(),&polls) && kind(r)==type && r->ptr==target && (r->status>>24)==1;
}
static int command(unsigned type,unsigned slot,uint64_t p,unsigned *assigned) {
    if(hc.ci>=RING-1) return 0;
    volatile struct trb *t=&cmd[hc.ci++];
    trb(t,p,0,1u|(type<<10)|(slot<<24));
    wr(hc.door,0);
    struct trb r;
    if(!completion(33,pa(t),&r)) return 0;
    const unsigned id=r.ctl>>24;
    if(assigned) *assigned=id;
    return !slot || id==slot;
}
static int ep0_event(const struct trb *r) {
    return kind(r)==32 && r->ctl>>24==hc.slot && ((r->ctl>>16)&31u)==1 &&
           !(r->ctl&(1u<<2)); /* raw TRB pointer, not Event Data */
}
static int control_done(unsigned i) {
    struct trb r;
    wr(hc.door+4*hc.slot,1);
    return completion(32,pa(&control[i]),&r) && !(r.status&0xffffff) && ep0_event(&r);
}
static int no_data(unsigned type,unsigned request,unsigned value,unsigned index) {
    if(hc.ti>RING-3) return 0;
    const unsigned i=hc.ti; hc.ti+=2;
    const uint64_t setup=type|((uint64_t)request<<8)|((uint64_t)value<<16)|((uint64_t)index<<32);
    trb(&control[i+1],0,0,1u|(4u<<10)|(1u<<5)|(1u<<16));
    trb(&control[i],setup,8,1u|(2u<<10)|(1u<<6));
    return control_done(i+1);
}
/* Control reads can finish on a short packet. With ISP on the Data Stage
   TRB, its event gives the residual, but only the subsequent successful
   Status Stage proves the whole control transfer finished. */
static int descriptor(unsigned type,unsigned n) {
    if(!n || n>sizeof(data) || hc.ti>RING-4) return -1;
    const unsigned i=hc.ti; hc.ti+=3;
    const uint64_t setup=UINT64_C(0x680)|((uint64_t)type<<24)|((uint64_t)n<<48);
    trb(&control[i+2],0,0,1u|(4u<<10)|(1u<<5));
    trb(&control[i+1],pa(data),n,1u|(3u<<10)|(1u<<16)|(1u<<2));
    trb(&control[i],setup,8,1u|(2u<<10)|(1u<<6)|(3u<<16));
    wr(hc.door+4*hc.slot,1);
    const uint64_t start=stamp();
    struct trb r;
    unsigned polls=0,actual=n;
    if(!wait_event(&r,start,&polls) || !ep0_event(&r)) return -1;
    if(r.ptr==pa(&control[i+1])) {
        const unsigned remaining=r.status&0xffffff;
        if(r.status>>24!=13 || !remaining || remaining>n) return -1;
        actual-=remaining;
        if(!wait_event(&r,start,&polls) || !ep0_event(&r)) return -1;
    }
    if(r.ptr!=pa(&control[i+2]) || r.status!=(1u<<24)) return -1;
    return (int)actual;
}
static unsigned le16(const volatile uint8_t *p) { return p[0]|((unsigned)p[1]<<8); }
static void endpoint(uint32_t *ep,uint64_t ring,unsigned packet,unsigned type) {
    ep[1]=(packet<<16)|(type<<3)|(3u<<1);
    ep[2]=(uint32_t)ring|1u; ep[3]=(uint32_t)(ring>>32);
}
static void clear_words(uint32_t *p,unsigned n) { for(unsigned i=0;i<n;i++) p[i]=0; }
/* 0: unsupported device; -1: failed transaction, stop the controller. */
static int bind_keyboard(unsigned port,unsigned speed) {
    if(speed<1 || speed>3) return 0;
    unsigned slot=0;
    phase="enable-slot";
    if(!command(9,0,0,&slot) || !slot || slot>hc.slots) return -1;
    hc.slot=slot;
    clear_words(dma.input,sizeof(dma.input)/4); clear_words(dma.output,sizeof(dma.output)/4);
    for(unsigned i=0;i<RING;i++) trb(&control[i],0,0,0);
    hc.ti=0; dma.dcbaa[slot]=pa(dma.output);
    uint32_t *sc=dma.input+hc.stride, *ep=dma.input+hc.stride*2;
    const unsigned mps=speed==3?64:8;
    dma.input[1]=3; sc[0]=(speed<<20)|(1u<<27); sc[1]=port<<16;
    endpoint(ep,pa(control),mps,4); ep[4]=8;
    barrier();
    phase="address"; if(!command(11,slot,pa(dma.input),0)) return -1;
    phase="device-header"; int received=descriptor(1,8);
    if(received<0) return -1;
    if(received<8 || data[0]!=18 || data[1]!=1) goto skip;
    if(data[7]!=mps) {
        const unsigned n=data[7];
        if(speed!=1 || (n!=16 && n!=32 && n!=64)) goto skip;
        dma.input[1]=2; endpoint(ep,pa(control),n,4); barrier();
        if(!command(13,slot,pa(dma.input),0)) return -1;
    }
    /* Fetch a complete device descriptor in a bounded read. A standard
       18-byte reply to 64 bytes is valid, not a stalled transaction. */
    phase="device"; received=descriptor(1,64);
    if(received<0) return -1;
    if(received!=18 || data[0]!=18 || data[1]!=1 || data[17]!=1) goto skip;
    phase="configuration-header"; received=descriptor(2,9);
    if(received<0) return -1;
    if(received<9 || data[0]!=9 || data[1]!=2) goto skip;
    const unsigned n=le16(data+2);
    if(n<9 || n>sizeof(data)) goto skip;
    phase="configuration"; received=descriptor(2,n);
    if(received<0) return -1;
    usb_boot_ep r;
    if((unsigned)received!=n || !usb_boot_recipe(data,(unsigned)received,speed,&r)) goto skip;
    hc.dci=(r.address&15)*2+1;
    clear_words(dma.input+hc.stride*2,(sizeof(dma.input)/4)-hc.stride*2);
    dma.input[1]=1u|(UINT32_C(1)<<hc.dci);
    sc[0]=(sc[0]&0x07ffffffu)|(hc.dci<<27);
    ep=dma.input+hc.stride*(hc.dci+1);
    endpoint(ep,pa(intr_in),r.packet,7); ep[0]=r.interval<<16;
    ep[4]=(r.packet<<16)|USB_BOOT_REPORT;
    barrier();
    phase="configure-keyboard"; if(!command(12,slot,pa(dma.input),0) || !no_data(0,9,r.config,0) ||
       !no_data(0x21,0x0b,0,r.iface) || !no_data(0x21,0x0a,0,r.iface)) return -1;
    hc.port=port; return 1;
skip:
    if(!command(10,slot,0,0)) return -1;
    dma.dcbaa[slot]=0; hc.slot=0;
    return 0;
}
static uint64_t port_reg(unsigned port) { return hc.op+0x400+16*(port-1); }

/* The final ring entry links to the beginning and toggles producer cycle.
   A report slot is queued again only after the controller completed the TD
   that owned it, and TDs on one endpoint complete in order, so a completion
   can never authorize reusing a slot that is still in flight. NAK is not
   timeout: an idle keyboard leaves every TD pending. */
static void submit(unsigned slot) {
    volatile struct trb *t=&intr_in[hc.ii];
    const unsigned cycle=hc.ic;
    hc.td[slot]=pa(t);
    if(++hc.ii==RING-1) {
        trb(&intr_in[RING-1],pa(intr_in),0,cycle|(6u<<10)|(1u<<1));
        hc.ii=0; hc.ic^=1;
    }
    trb(t,pa(report_dma+slot*USB_BOOT_REPORT),USB_BOOT_REPORT,
        cycle|(1u<<10)|(1u<<5)|(1u<<2));
    wr(hc.door+4*hc.slot,hc.dci);
}

static enum usb_keyboard_state stop(void) {
    hc.active=0;
    wr(hc.op,0);
    const int halted=available(hc.op+4,HALTED,HALTED);
    /* Never restore an inherited Bus Master bit after taking ownership.
       Keep the private image pages reserved even if we cannot prove halt. */
    const uint16_t p=(uint16_t)q35_pci_read32(hc.pci,4);
    q35_pci_write_command(hc.pci,(p&~4u)|0x400u);
    hc.quarantine=!halted || !!(q35_pci_read32(hc.pci,4)&4u);
    return hc.quarantine?USB_KEY_QUARANTINED:USB_KEY_REFUSED;
}
static int legacy_handoff(uint64_t bar,uint64_t len,unsigned hcc) {
    uint64_t at=(hcc>>16)*4u;
    /* Extended capabilities have forward, relative DWORD links. */
    for(unsigned i=0;at && i<64;++i) {
        if(at<0x20 || !in_range(at,4,len)) return 0;
        const uint32_t v=rd(bar+at);
        if(v==UINT32_MAX) return 0;
        if((v&255)==1) {
            if(!in_range(at,8,len)) return 0;
            wr(bar+at,v|(1u<<24));
            if(!available(bar+at,(1u<<16)|(1u<<24),1u<<24)) return 0;
            /* No SMI or interrupt delivery for the currently polled host. */
            wr(bar+at+4,0);
        }
        const unsigned rel=(v>>8)&255;
        at=rel?at+4u*rel:0;
    }
    return !at;
}
struct match { pci_address addr; unsigned count; };
static void collect(const pci_function *p,void *opaque) {
    struct match *m=opaque;
    /* The supported QEMU model is explicitly bounded; this does not
       enable arbitrary hardware with the same class code. */
    if(p->vendor==0x1b36 && p->device==0x000d && p->header_type==0 &&
       (q35_pci_read32(p->address,8)>>8)==0x0c0330) {
        m->addr=p->address; ++m->count;
    }
}
static int bar0(pci_address a,uint64_t *base,uint64_t *span,int (*outside_ram)(uint64_t,uint64_t)) {
    const uint32_t lo=q35_pci_read32(a,0x10);
    if((lo&1) || ((lo&6)!=0 && (lo&6)!=4)) return 0;
    const int is64=(lo&6)==4;
    const uint32_t hi=is64?q35_pci_read32(a,0x14):0;
    const uint16_t cfg=(uint16_t)q35_pci_read32(a,4);
    /* Stop command/address decoding before sizing; restore the actual BAR
       before re-enabling memory cycles. No DMA is enabled yet. */
    q35_pci_write_command(a,(cfg&~7u)|0x400);
    if(q35_pci_read32(a,4)&7u) return 0;
    q35_pci_write32(a,0x10,UINT32_MAX);
    if(is64) q35_pci_write32(a,0x14,UINT32_MAX);
    const uint32_t l=q35_pci_read32(a,0x10)&~15u, h=is64?q35_pci_read32(a,0x14):UINT32_MAX;
    q35_pci_write32(a,0x10,lo);
    if(is64) q35_pci_write32(a,0x14,hi);
    const uint64_t mask=((uint64_t)h<<32)|l;
    *base=((uint64_t)hi<<32)|(lo&~15u);
    *span=~mask+1;
    if(*span<0x1000 || *span>0x100000 || (*span&(*span-1)) || (*base&(*span-1)) ||
       *base<0x80000000u || *base>UINT64_MAX-*span || !outside_ram(*base,*span)) return 0;
    q35_pci_write_command(a,(cfg&~5u)|0x402);
    return (q35_pci_read32(a,4)&7u)==2u;
}
static enum usb_keyboard_state start(uint64_t len) {
    const uint64_t b=hc.base;
    const unsigned cap=rd(b)&255u,hcs=rd(b+4),hcs2=rd(b+8),hcc=rd(b+16);
    const unsigned ports=hcs>>24,slots=hcs&255u;
    const uint64_t db=rd(b+20)&~3u,rt=rd(b+24)&~31u;
    const uint64_t end=cap+0x400+16*ports, doors=4*(MAXSLOT+1);
    phase="capabilities";
    if(cap<0x20 || (cap&3) || !ports || ports>32 || !slots || !(hcs&0x7ff00) ||
       (hcs2&0xffe00000) || !in_range(cap,0x400+16*ports,len) || !in_range(rt,0x40,len) ||
       !in_range(db,doors,len) || rt<end || db<end || !(rt+0x40<=db || db+doors<=rt) ||
       !legacy_handoff(b,len,hcc)) { detail(); return USB_KEY_REFUSED; }
    hc.op=b+cap; hc.intr=b+rt+32; hc.door=b+db; hc.stride=(hcc&4)?16:8;
    hc.slots=slots<MAXSLOT?slots:MAXSLOT; hc.cycle=1; hc.ic=1;
    phase="handoff"; wr(hc.op,0);
    if(!available(hc.op+4,HALTED|CNR,HALTED)) { detail(); return stop(); }
    phase="reset"; wr(hc.op,RESET);
    if(!available(hc.op,RESET,0) || !available(hc.op+4,HALTED|CNR,HALTED) || !(rd(hc.op+8)&1)) { detail(); return stop(); }
    /* Model reads ERST on ERSTBA writes, before Run. All pending firmware
       work is halted/reset; only now may the controller DMA into our pages. */
    const uint16_t config=(uint16_t)q35_pci_read32(hc.pci,4);
    q35_pci_write_command(hc.pci,config|0x406u);
    phase="bus-master";
    if((q35_pci_read32(hc.pci,4)&7u)!=6u) { detail(); return stop(); }
    dma.seg=(struct erst){pa(event),RING,0};
    barrier();
    wr(hc.op+0x38,hc.slots); ptr(hc.op+0x30,pa(dma.dcbaa)); ptr(hc.op+0x18,pa(cmd)|1u);
    wr(hc.intr,0); wr(hc.intr+8,1); ptr(hc.intr+24,pa(event)); ptr(hc.intr+16,pa(&dma.seg));
    phase="run"; wr(hc.op,RUN);
    if(!available(hc.op+4,HALTED|FAULT,0)) { detail(); return stop(); }
    for(unsigned port=1;port<=ports;port++) {
        const uint64_t p=port_reg(port);
        unsigned status=rd(p);
        if(!(status&CCS)) continue;
        if(!(status&PED)) {
            wr(p,(status&PP)|PR);
            if(!available(p,PR|PED|CCS,PED|CCS)) continue;
            status=rd(p);
        }
        const int result=bind_keyboard(port,(status>>10)&15u);
        if(result<0) { detail(); return stop(); }
        if(result) {
            hc.active=1; hc.head=0;
            for(unsigned slot=0;slot<REPORTS;slot++) submit(slot);
            return USB_KEY_READY;
        }
    }
    phase="no-supported-device"; detail(); return stop();
}
enum usb_keyboard_state usb_keyboard_init(int (*outside_ram)(uint64_t,uint64_t)) {
    static unsigned attempted;
    if(attempted) return hc.quarantine?USB_KEY_QUARANTINED:hc.active?USB_KEY_READY:USB_KEY_REFUSED;
    attempted=1;
    struct match m={0};
    pci_enumerate(q35_pci_read32,collect,&m);
    if(!m.count) return USB_KEY_NONE;
    if(m.count!=1 || !outside_ram ||
       pa(report_dma)>UINT32_MAX-(PAGE-1) || pa(data)>UINT32_MAX-(PAGE-1) ||
       pa(&dma)>UINT32_MAX-(sizeof(dma)-1) || pa(cmd)>UINT32_MAX-(PAGE-1) ||
       pa(event)>UINT32_MAX-(PAGE-1) || pa(control)>UINT32_MAX-(PAGE-1) ||
       pa(intr_in)>UINT32_MAX-(PAGE-1)) return USB_KEY_REFUSED;
    hc.pci=m.addr;
    uint64_t len=0;
    phase="bar";
    if(!bar0(m.addr,&hc.base,&len,outside_ram)) { detail(); return USB_KEY_REFUSED; }
    window=(eidolon_display){.base=hc.base,.bytes=len};
    fb_map map;
    if(!fb_map_start_mmio(&map,&window)) return USB_KEY_REFUSED;
    registers=fb_map_pixel(&map,&window,hc.base);
    const enum usb_keyboard_state result=start(len);
    fb_map_end(&map);
    return result;
}

int usb_keyboard_active(void) { return hc.active!=0; }
static int poll_report(uint8_t buf[USB_BOOT_REPORT]) {
    if((rd(hc.op+4)&(HALTED|FAULT)) || !(rd(port_reg(hc.port))&CCS)) goto failed;
    struct trb r;
    for(unsigned i=0;i<16 && pop(&r);i++) {
        if(kind(&r)==34) continue;
        const unsigned slot=hc.head;
        if(kind(&r)!=32 || r.ptr!=hc.td[slot] ||
           r.ctl>>24!=hc.slot || ((r.ctl>>16)&31)!=hc.dci) goto failed;
        hc.head=(slot+1)%REPORTS;
        const unsigned cc=r.status>>24, remaining=r.status&0xffffff;
        if((cc!=1 && cc!=13) || remaining>USB_BOOT_REPORT) goto failed;
        /* Ignore partial or malformed data rather than turning it into key presses. */
        const volatile uint8_t *report=report_dma+slot*USB_BOOT_REPORT;
        if(!remaining) for(unsigned j=0;j<USB_BOOT_REPORT;j++) buf[j]=report[j];
        submit(slot);
        return remaining?0:1;
    }
    return 0;
failed:
    serial_write(stop()==USB_KEY_QUARANTINED?"\nEIDOLON_USB_KEYBOARD quarantined\n":
                 "\nEIDOLON_USB_KEYBOARD stopped\n");
    return -1;
}
int usb_keyboard_poll(uint8_t buf[USB_BOOT_REPORT]) {
    if(!hc.active) return 0;
    fb_map map;
    if(!fb_map_start_mmio(&map,&window)) {
        hc.active=0; hc.quarantine=1;
        const uint16_t p=(uint16_t)q35_pci_read32(hc.pci,4);
        q35_pci_write_command(hc.pci,(p&~4u)|0x400u);
        serial_write("\nEIDOLON_USB_KEYBOARD quarantined\n");
        return -1;
    }
    registers=fb_map_pixel(&map,&window,hc.base);
    const int result=poll_report(buf);
    fb_map_end(&map);
    return result;
}
