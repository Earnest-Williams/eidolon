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
    if (i->pixel_format > 1 || !m->base || (m->base & 3) ||
        i->width < 192 || i->height < 192 || i->width > 4096 || i->height > 4096 ||
        i->stride < i->width || i->stride > 8192) return;
    uint64_t used = (uint64_t)i->stride * i->height * 4;
    if (used > m->bytes || m->base >= UINT64_C(0x100000000) ||
        used > UINT64_C(0x100000000) - m->base) return;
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

static uint32_t pixel(uint32_t format, uint32_t color) {
    /* Canonical 0xRRGGBB. GOP format 0 stores R first, format 1 B first. */
    return format == 1 ? color :
        ((color >> 16) & 0xff) | (color & 0xff00) | ((color & 0xff) << 16);
}

int eidolon_display_probe(const eidolon_handoff *h) {
    const eidolon_display *d = &h->display;
    if (!d->base || !disjoint_from_ram(h)) return 0;
    volatile uint32_t *fb = (volatile uint32_t *)(uintptr_t)d->base;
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
            fb[(size_t)y * d->stride + x] = c;
        }
    }
    return 1;
}
