#ifndef EIDOLON_KEYBOARD_H
#define EIDOLON_KEYBOARD_H
#include <stdint.h>

/* PS/2 keyboard decoding: scan code set 1 (what an 8042 with translation
 * enabled delivers) to the bytes a serial terminal would send, so the
 * console has one input language.
 *
 * - Printable keys produce UTF-8 for the selected layout (US or UK).
 *   Shift and Caps Lock work as usual; Ctrl+letter gives the control
 *   byte; Alt+key prefixes ESC; on the UK layout AltGr (right Alt) gives
 *   the layout's third level (AltGr+4 is the euro sign).
 * - Enter (either) gives CR, Backspace DEL, Tab TAB, Escape ESC.
 * - Arrows, Home, End, Insert, Delete, Page Up and Page Down give the
 *   xterm sequences (ESC [ A ... ESC [ 6 ~).
 * - The keypad gives digits and operators (Num Lock is not tracked).
 * - Function keys, lock keys other than Caps Lock, Print Screen and Pause
 *   give no text. Releases give no text.
 * Every make and break code (other than Pause and the fake shifts) also
 * completes a key event.
 * Pure: no hardware access, host-tested. */
enum kbd_layout { KBD_US, KBD_UK };
enum { KBD_OUT=8 };
/* Key events, for programs that want keys rather than text. key is the
 * set 1 make code, plus 0x100 for E0-prefixed keys. text is what the key
 * typed (UTF-8, empty for releases and non-text keys). Auto-repeat gives
 * repeated down events. */
enum { KBD_SHIFT=1, KBD_CTRL=2, KBD_ALT=4, KBD_ALTGR=8, KBD_CAPS=16 };
typedef struct {
    uint16_t key;
    uint8_t down, mods, text_len;
    uint8_t text[4];
} kbd_event;
typedef struct {
    unsigned layout, shift_l, shift_r, ctrl_l, ctrl_r, alt_l, alt_r, altgr, caps;
    unsigned prefix;   /* 0, 0xe0, or 0xe1 */
    unsigned skip;     /* bytes left in a Pause sequence */
    unsigned has_event;
    kbd_event event;   /* the key the last kbd_feed completed, if has_event */
} kbd;

void kbd_init(kbd *,unsigned layout);
/* Feed one scan code byte; write up to KBD_OUT bytes to out; return count. */
unsigned kbd_feed(kbd *,uint8_t code,uint8_t out[KBD_OUT]);
const char *kbd_layout_name(unsigned);
/* A stable lower-case name for a key ("a", "1", "enter", "left", "f1",
   "kp7", "shift", ...), or "unknown". */
const char *kbd_key_name(uint16_t key);
#endif
