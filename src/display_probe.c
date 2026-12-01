#include "display_probe.h"
#include "display.h"
#include "serial.h"

int eidolon_display_probe(const eidolon_handoff *h) {
    const eidolon_display *d = &h->display;
    fb_map map;
    unsigned cache;
    if (!d->bytes || !fb_disjoint_from_ram(h) || !fb_map_start(&map,d,&cache)) return 0;
    serial_write(cache==FB_WC?"EIDOLON_DISPLAY_CACHE WC PAT (subject to MTRR)\n":
                 cache==FB_UC_MINUS?"EIDOLON_DISPLAY_CACHE UC- PAT (preserves WC MTRR)\n":
                                    "EIDOLON_DISPLAY_CACHE UC\n");
    serial_write("EIDOLON_DISPLAY_PHYSICAL "); serial_hex(d->base); serial_write("\n");
    const uint32_t background = fb_pixel(d->format, 0x202430);
    const uint32_t tile = fb_pixel(d->format, 0x353b4d);
    const uint32_t xcolor = fb_pixel(d->format, 0x55bbff);
    const uint32_t ocolor = fb_pixel(d->format, 0xffa750);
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
            if(!(at&3)) *(volatile uint32_t *)fb_map_pixel(&map,d,at)=c;
            else for(unsigned byte=0;byte<4;byte++)
                *(volatile uint8_t *)fb_map_pixel(&map,d,at+byte)=(uint8_t)(c>>(byte*8));
        }
    }
    fb_map_end(&map);
    return 1;
}
