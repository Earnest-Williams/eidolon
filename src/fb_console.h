#ifndef EIDOLON_FB_CONSOLE_H
#define EIDOLON_FB_CONSOLE_H
#include <stdint.h>

/* The terminal model behind the framebuffer console: a grid of cells fed
 * the same byte stream as the serial line, interpreting the subset of
 * control and escape sequences the kernel and its line editor emit.
 * Pure and host-tested; drawing is separate.
 *
 * - UTF-8 is decoded. U+0020..U+007E and U+00A0..U+00FF have glyphs;
 *   anything else, and malformed bytes, draw a placeholder box.
 * - CR, LF, BS, TAB (to the next multiple of 8) and BEL (ignored).
 * - CSI s / u save and restore the cursor; the saved row follows scrolling.
 * - CSI J (0 or 2), CSI K, CSI H / f, CSI A/B/C/D, and SGR 0, 7 and 27
 *   (reverse video). Other sequences are consumed and ignored.
 * - Writing past the last column wraps; a newline on the last row scrolls. */
enum { FBC_MAX_COLS=256, FBC_MAX_ROWS=128, FBC_PLACEHOLDER=191, FBC_REVERSE=0x8000 };
typedef struct {
    unsigned cols, rows, col, row, saved_col, saved_row;
    uint16_t cells[FBC_MAX_ROWS][FBC_MAX_COLS]; /* glyph index | FBC_REVERSE */
    uint8_t dirty[FBC_MAX_ROWS];
    unsigned all_dirty, reverse;
    /* Parser */
    unsigned state, params[4], nparams;
    uint32_t cp;
    unsigned need;
} fbc;

void fbc_init(fbc *,unsigned cols,unsigned rows);
void fbc_feed(fbc *,uint8_t);
/* Glyph index for a code point, or FBC_PLACEHOLDER. */
unsigned fbc_glyph(uint32_t cp);
#endif
