#ifndef EIDOLON_DISPLAY_H
#define EIDOLON_DISPLAY_H
#include "efi.h"
#include "handoff.h"

/* Before ExitBootServices: record the console GOP framebuffer, if any. */
void eidolon_capture_display(eidolon_display *out, efi_system_table *st);

/* After it: a private supervisor-only 2 MiB virtual window onto the
 * framebuffer, in an unused top-level slot of a copy of the current page
 * tables. fb_map_start switches CR3 to the copy; fb_map_end restores it.
 * Callers keep interrupts off in between. */
typedef struct {
    uint64_t saved, active, va, flags, chunk;
} fb_map;
enum fb_cache { FB_UC=0, FB_WC=1, FB_UC_MINUS=7 };
/* The framebuffer must not overlap any memory-map range other than
   reserved or MMIO. */
int fb_disjoint_from_ram(const eidolon_handoff *h);
int fb_map_start(fb_map *m, const eidolon_display *d, unsigned *cache);
/* Same temporary window, with strict UC for register access. Caller validates
   the MMIO range and uses only one active window with interrupts off. */
int fb_map_start_mmio(fb_map *m, const eidolon_display *d);
uintptr_t fb_map_pixel(fb_map *m, const eidolon_display *d, uint64_t at);
void fb_map_end(fb_map *m);
/* Canonical 0xRRGGBB to the GOP pixel format (0: RGB, 1: BGR). */
uint32_t fb_pixel(uint32_t format, uint32_t color);
#endif
