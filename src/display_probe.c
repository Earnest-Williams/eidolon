#include "display_probe.h"
#include "uefi_probe.h" /* Firmware GOP ABI only. */
#include "serial.h"

void eidolon_capture_display(eidolon_display *out, efi_system_table *st) {
    static const efi_guid gop = EFI_GOP_GUID;
    void *raw = 0;
    efi_boot_services *bs = st->boot_services;
    /* This build deliberately accepts only the selected console GOP. */
    if (!st->console_out_handle ||
        bs->handle_protocol(st->console_out_handle, &gop, &raw) != EFI_SUCCESS || !raw) {
        efi_handle *handles = 0;
        size_t count = 0;
        if (bs->locate_handle_buffer(EFI_BY_PROTOCOL, &gop, 0, &count, &handles) != EFI_SUCCESS || !handles)
            return;
        raw = 0;
        if (count == 1) (void)bs->handle_protocol(handles[0], &gop, &raw);
        (void)bs->free_pool(handles);
        if (!raw) return;
    }
    const probe_gop_mode *m = ((probe_gop *)raw)->mode;
    if (!m || !m->info || m->info_size < sizeof(*m->info)) return;
    const probe_gop_info *i = m->info;
    if (i->pixel_format > 1 || !i->width || !i->height || i->stride < i->width) return;
    const uint64_t pixels = (uint64_t)i->stride * i->height;
    if (pixels > UINT64_MAX / 4) return;
    const uint64_t used = pixels * 4;
    if (used > m->bytes || used > UINT64_MAX - m->base) return;
    out->base = m->base;
    out->bytes = used;
    out->width = i->width;
    out->height = i->height;
    out->stride = i->stride;
    out->format = i->pixel_format;
}

static uint64_t read_le(const uint8_t *p, unsigned bytes) {
    uint64_t v = 0;
    for (unsigned i = 0; i < bytes; ++i) v |= (uint64_t)p[i] << (i * 8);
    return v;
}

static int disjoint_from_ram(const eidolon_handoff *h) {
    const eidolon_display *d = &h->display;
    for (size_t at = 0; at < h->map_bytes; at += h->descriptor_bytes) {
        const uint8_t *row = (const uint8_t *)h->memory_map + at;
        const uint64_t type = read_le(row, 4);
        if (type == 0 || type == 11) continue; /* Reserved or MMIO. */
        const uint64_t start = read_le(row + 8, 8), pages = read_le(row + 24, 8);
        if (pages > (UINT64_MAX - start) / 4096) return 0;
        if (pages && start < d->base + d->bytes && d->base < start + pages * 4096) return 0;
    }
    return 1;
}

/* A private supervisor-only 2 MiB virtual window, in an unused top-level
 * slot. Keep the existing boot mappings in our root for code and stack.
 * Map only framebuffer pages, with 4 KiB leaves even at both ends. Sliding
 * the window uses fixed table memory and does not bound framebuffer size.
 * This single-CPU probe runs with interrupts disabled and restores CR3. */
#define FB_WINDOW UINT64_C(0x200000)
#define FB_PAGE UINT64_C(0x1000)
#define FB_ADDR UINT64_C(0x000ffffffffff000)
#define FB_PRESENT UINT64_C(1)
#define FB_WRITE UINT64_C(2)
static _Alignas(4096) uint64_t fb_root[512], fb_l4[512], fb_l3[512], fb_l2[512], fb_l1[512];

typedef struct {
    uint64_t saved, active, va, flags, chunk;
} fb_map;

static void cpuid(uint32_t leaf,uint32_t *a,uint32_t *d) {
    uint32_t b,c;
    __asm__ volatile("cpuid":"=a"(*a),"=b"(b),"=c"(c),"=d"(*d):"a"(leaf),"c"(0));
}

enum fb_cache { FB_UC=0, FB_WC=1, FB_UC_MINUS=7 };

static uint64_t cache_flags(unsigned *cache) {
    uint32_t a,d;
    cpuid(1,&a,&d);
    *cache=FB_UC;
    if(!(d&(1u<<16))) return 0x18; /* Legacy PCD + PWT: UC. */
    uint32_t lo,hi;
    __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0x277u));
    uint64_t pat=((uint64_t)hi<<32)|lo;
    const unsigned order[]={FB_WC,FB_UC_MINUS,FB_UC};
    for(unsigned rank=0;rank<sizeof(order)/sizeof(order[0]);rank++) {
        for(unsigned i=0;i<8;i++) {
            if(((pat>>(i*8))&255)!=order[rank]) continue;
            *cache=order[rank];
            return ((uint64_t)(i&3)<<3) | ((i&4)?UINT64_C(0x80):0);
        }
    }
    return UINT64_MAX; /* No known-safe cache type. */
}

static uint64_t parent(uint64_t *table) {
    return (uintptr_t)table | FB_PRESENT | FB_WRITE;
}

static int map_start(fb_map *m,const eidolon_display *d) {
    uint32_t a,flags,width=36;
    cpuid(0x80000000u,&a,&flags);
    if(a>=0x80000008u) { cpuid(0x80000008u,&a,&flags); width=a&255; }
    if(width<32 || width>52 || (d->base+d->bytes-1)>>width) return 0;

    unsigned cache;
    m->flags=cache_flags(&cache);
    if(m->flags==UINT64_MAX) return 0;
    uint32_t efer_lo,efer_hi;
    __asm__ volatile("rdmsr":"=a"(efer_lo),"=d"(efer_hi):"c"(0xc0000080u));
    if(efer_lo&(1u<<11)) m->flags|=UINT64_C(1)<<63; /* NX when enabled. */
    uint64_t cr4;
    __asm__ volatile("mov %%cr3,%0; mov %%cr4,%1":"=r"(m->saved),"=r"(cr4));
    const int la57=!!(cr4&(1u<<12));
    const uint64_t *old=(const uint64_t *)(uintptr_t)(m->saved&FB_ADDR);
    unsigned slot=0;
    for(unsigned i=0;i<512;i++) fb_root[i]=old[i];
    for(unsigned i=512;i-->1;) {
        if(!(fb_root[i]&FB_PRESENT)) { slot=i; break; }
    }
    if(!slot) return 0;
    const unsigned shift=la57?48:39;
    m->va=(uint64_t)slot<<shift;
    if(slot&256) m->va|=UINT64_MAX<<(shift+9);
    fb_root[slot]=parent(la57?fb_l4:fb_l3);
    if(la57) fb_l4[0]=parent(fb_l3);
    fb_l3[0]=parent(fb_l2);
    fb_l2[0]=parent(fb_l1);
    m->active=(uintptr_t)fb_root|(m->saved&0xfff);
    m->chunk=UINT64_MAX;
    serial_write(cache==FB_WC?"EIDOLON_DISPLAY_CACHE WC PAT (subject to MTRR)\n":
                 cache==FB_UC_MINUS?"EIDOLON_DISPLAY_CACHE UC- PAT (preserves WC MTRR)\n":
                                    "EIDOLON_DISPLAY_CACHE UC\n");
    serial_write("EIDOLON_DISPLAY_PHYSICAL "); serial_hex(d->base); serial_write("\n");
    return 1;
}

static uintptr_t map_pixel(fb_map *m,const eidolon_display *d,uint64_t at) {
    const uint64_t chunk=at&~(FB_WINDOW-1);
    if(chunk!=m->chunk) {
        const uint64_t first=d->base&~(FB_PAGE-1), last=(d->base+d->bytes-1)&~(FB_PAGE-1);
        /* Finish prior device writes before replacing their virtual mapping. */
        __asm__ volatile("sfence":::"memory");
        for(unsigned i=0;i<512;i++) {
            const uint64_t frame=chunk+(uint64_t)i*FB_PAGE;
            fb_l1[i]=frame>=first && frame<=last?(frame|m->flags|FB_PRESENT|FB_WRITE):0;
        }
        __asm__ volatile("mov %0,%%cr3"::"r"(m->active):"memory");
        m->chunk=chunk;
    }
    return (uintptr_t)(m->va+(at-chunk));
}

static uint32_t pixel(uint32_t format, uint32_t color) {
    /* Canonical 0xRRGGBB. GOP format 0 stores R first, format 1 B first. */
    return format == 1 ? color :
        ((color >> 16) & 0xff) | (color & 0xff00) | ((color & 0xff) << 16);
}

int eidolon_display_probe(const eidolon_handoff *h) {
    const eidolon_display *d = &h->display;
    fb_map map;
    if (!d->bytes || !disjoint_from_ram(h) || !map_start(&map,d)) return 0;
    const uint32_t background = pixel(d->format, 0x202430);
    const uint32_t tile = pixel(d->format, 0x353b4d);
    const uint32_t xcolor = pixel(d->format, 0x55bbff);
    const uint32_t ocolor = pixel(d->format, 0xffa750);
    for (uint32_t y = 0; y < d->height; ++y) {
        for (uint32_t x = 0; x < d->width; ++x) {
            uint32_t c = background;
            if (x >= 16 && x < 184 && y >= 16 && y < 184) {
                uint32_t col = (x - 16) / 56, row = (y - 16) / 56;
                uint32_t dx = (x - 16) % 56, dy = (y - 16) % 56;
                if (dx < 52 && dy < 52) c = tile;
                if (row == 0 && col == 0 && dx >= 8 && dx < 44 && dy >= 8 && dy < 44 &&
                    ((dx + 2 >= dy && dy + 2 >= dx) || (dx + dy >= 49 && dx + dy <= 53))) c = xcolor;
                if (row == 1 && col == 1 && dx >= 8 && dx < 44 && dy >= 8 && dy < 44 &&
                    (dx < 12 || dx >= 40 || dy < 12 || dy >= 40)) c = ocolor;
            }
            const uint64_t at=d->base+((uint64_t)y*d->stride+x)*4;
            if(!(at&3)) *(volatile uint32_t *)map_pixel(&map,d,at)=c;
            else for(unsigned byte=0;byte<4;byte++)
                *(volatile uint8_t *)map_pixel(&map,d,at+byte)=(uint8_t)(c>>(byte*8));
        }
    }
    __asm__ volatile("sfence; mov %0,%%cr3"::"r"(map.saved):"memory");
    return 1;
}
