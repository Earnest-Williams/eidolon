#include "pci_ecam.h"
#include "efi.h"

#define LOW_LIMIT (UINT64_C(1)<<32)
#define PAGE UINT64_C(4096)
#define PRESENT UINT64_C(1)
#define NX (UINT64_C(1)<<63)
#define TABLE_ADDRESS UINT64_C(0x000ffffffffff000)

static int window(const eidolon_ecam *e) {
    return e && e->base && !(e->base&0xfffff) && e->first<=e->last &&
           e->base<=LOW_LIMIT-(((uint64_t)e->last+1)<<20);
}

uint64_t pci_ecam_address(const eidolon_ecam *e, pci_address a, uint16_t at) {
    if (!window(e) || a.bus<e->first || a.bus>e->last || a.slot>31 ||
        a.function>7 || at>0xffc || (at&3)) return 0;
    return e->base+((uint64_t)a.bus<<20)+((uint64_t)a.slot<<15)+
                   ((uint64_t)a.function<<12)+at;
}

static uint64_t le(const uint8_t *p, unsigned n) {
    uint64_t v=0;
    for (unsigned i=0; i<n; ++i) v|=(uint64_t)p[i]<<(8*i);
    return v;
}

int pci_ecam_usable(const eidolon_handoff *h, uint32_t host_id, uint64_t pciexbar) {
    if (!h || !window(&h->ecam) || host_id!=0x29c08086 || !(pciexbar&1) ||
        !h->memory_map || h->descriptor_version!=1 ||
        h->descriptor_bytes<sizeof(efi_memory_descriptor) ||
        !h->map_bytes || h->map_bytes>128*1024 || h->map_bytes%h->descriptor_bytes) return 0;

    /* Match only Q35's enabled 256 MiB PCIEXBAR encoding, below 4 GiB.
       Shorter-window mask interpretation differs among emulator versions;
       refuse those windows rather than mapping a plausible but wrong address. */
    const uint64_t mask=UINT64_C(0xf0000000);
    if ((pciexbar&~(mask|UINT64_C(1))) || (pciexbar&mask)!=h->ecam.base) return 0;

    /* Some firmware omits MMIO apertures from GetMemoryMap. PCIEXBAR
       supplies positive evidence; the map must not contradict it. */
    const uint64_t first=h->ecam.base+((uint64_t)h->ecam.first<<20);
    const uint64_t end=h->ecam.base+(((uint64_t)h->ecam.last+1)<<20);
    for (size_t i=0; i<h->map_bytes; i+=h->descriptor_bytes) {
        const uint8_t *d=(const uint8_t *)h->memory_map+i;
        const uint64_t type=le(d,4), base=le(d+8,8), pages=le(d+24,8);
        if ((base&(PAGE-1)) || pages>(UINT64_MAX-base)/PAGE) return 0;
        if (type!=0 && type!=11 && pages && base<end && first<base+pages*PAGE)
            return 0; /* Anything other than reserved or EfiMemoryMappedIO. */
    }
    return 1;
}

/* Do not interpret conventional-only devices' bytes beyond 0xff as
   PCIe headers. Low capability-pointer bits are reserved in PCI: ignore
   them at both the head and each link before checking range and cycles. */
int pci_ecam_has_express(const pci_function *f, pci_read32_fn read32) {
    if (!f || !read32 || f->header_type>1 || !(read32(f->address,4)&(1u<<20))) return 0;
    unsigned at=read32(f->address,0x34)&0xfcu;
    uint64_t seen=0;
    while (at>=0x40) { /* The mask keeps each header aligned and <= 0xfc. */
        const uint64_t bit=UINT64_C(1)<<(at/4);
        if (seen&bit) return 0;
        seen|=bit;
        const uint32_t cap=read32(f->address,(uint8_t)at);
        if ((cap&0xffu)==0x10) return 1;
        at=(cap>>8)&0xfcu;
    }
    return 0;
}

/* The firmware's mappings for code/stack stay intact. The new high slot
   and every parent are supervisor-only. No configuration page is writable. */
static _Alignas(4096) uint64_t root[512], l4[512], l3[512], l2[512], l1[512];
static struct {
    eidolon_ecam window;
    uint64_t original_cr3, virtual_page, physical_page, flags;
} ecam;

static void cpuid(uint32_t leaf,uint32_t *a,uint32_t *d) {
    uint32_t b,c;
    __asm__ volatile("cpuid":"=a"(*a),"=b"(b),"=c"(c),"=d"(*d):"0"(leaf),"2"(0));
}

static uint64_t msr(uint32_t which) {
    uint32_t a,d;
    __asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(which));
    return ((uint64_t)d<<32)|a;
}

static uint64_t uncached(unsigned pat) {
    if (!pat) return 0x18; /* Legacy PWT + PCD: UC. */
    const uint64_t table=msr(0x277);
    for (unsigned i=0;i<8;i++)
        if (!((table>>(8*i))&0xffu))
            return ((uint64_t)(i&3)<<3)|((i&4)?0x80u:0);
    return UINT64_MAX; /* Not even UC- or WC is suitable for registers. */
}

static uint64_t parent(const uint64_t *table) {
    return (uintptr_t)table|PRESENT;
}

int q35_pci_ecam_start(const eidolon_handoff *h) {
    if (ecam.virtual_page || !h || !h->ecam.base) return 0;
    uint64_t rflags;
    __asm__ volatile("pushfq; popq %0":"=r"(rflags));
    if (rflags&(UINT64_C(1)<<9)) return 0;
    const pci_address mch={0,0,0};
    const uint32_t id=q35_pci_read32(mch,0);
    if (id!=0x29c08086) return 0;
    uint64_t bar=q35_pci_read32(mch,0x60);
    bar|=(uint64_t)q35_pci_read32(mch,0x64)<<32;
    if (!pci_ecam_usable(h,id,bar)) return 0;

    uint32_t a,d;
    cpuid(1,&a,&d);
    const uint64_t flags=uncached(d&(1u<<16));
    if (flags==UINT64_MAX) return 0;

    uint64_t cr4;
    __asm__ volatile("mov %%cr3,%0; mov %%cr4,%1":"=r"(ecam.original_cr3),"=r"(cr4));
    const unsigned levels5=!!(cr4&(1u<<12)), shift=levels5?48:39;
    /* Like the seed's current entry and GOP probe, this path assumes
       firmware page-table memory is identity-addressable. */
    const uint64_t *old=(const uint64_t *)(uintptr_t)(ecam.original_cr3&TABLE_ADDRESS);
    unsigned slot=0;
    for (unsigned i=0;i<512;i++) root[i]=old[i];
    for (unsigned i=512;i-->1;) if (!(root[i]&PRESENT)) { slot=i; break; }
    if (!slot) return 0;
    root[slot]=parent(levels5?l4:l3);
    if (levels5) l4[0]=parent(l3);
    l3[0]=parent(l2);
    l2[0]=parent(l1);
    l1[0]=0;
    ecam.window.base=h->ecam.base;
    ecam.window.first=h->ecam.first;
    ecam.window.last=h->ecam.last;
    ecam.flags=flags|PRESENT|((msr(0xc0000080)&(1u<<11))?NX:0);
    ecam.physical_page=0;
    ecam.virtual_page=(uint64_t)slot<<shift;
    if (slot&256) ecam.virtual_page|=UINT64_MAX<<(shift+9);
    const uint64_t cr3=(uintptr_t)root|(ecam.original_cr3&0xfff);
    __asm__ volatile("mov %0,%%cr3"::"r"(cr3):"memory");
    if (!ecam.window.first) {
        uint32_t observed;
        if (!q35_pci_ecam_read32(mch,0,&observed) || observed!=id) {
            q35_pci_ecam_stop();
            return 0;
        }
    }
    return 1;
}

void q35_pci_ecam_stop(void) {
    if (!ecam.virtual_page) return;
    __asm__ volatile("mov %0,%%cr3"::"r"(ecam.original_cr3):"memory");
    l1[0]=0;
    ecam.virtual_page=0;
}

int q35_pci_ecam_read32(pci_address a, uint16_t at, uint32_t *value) {
    if (!ecam.virtual_page || !value) return 0;
    const uint64_t addr=pci_ecam_address(&ecam.window,a,at);
    if (!addr) return 0;
    const uint64_t page=addr&~(PAGE-1);
    if (ecam.physical_page!=page) {
        l1[0]=page|ecam.flags;
        __asm__ volatile("invlpg (%0)"::"r"(ecam.virtual_page):"memory");
        ecam.physical_page=page;
    }
    *value=*(volatile const uint32_t *)(uintptr_t)(ecam.virtual_page+(addr&(PAGE-1)));
    return 1;
}

uint32_t q35_pci_inventory_read32(pci_address a,uint8_t at) {
    uint32_t value;
    return q35_pci_ecam_read32(a,at&0xfcu,&value)?value:q35_pci_read32(a,at);
}
