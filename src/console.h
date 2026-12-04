#ifndef EIDOLON_CONSOLE_H
#define EIDOLON_CONSOLE_H
#include <stdint.h>
#include "handoff.h"
#include "keyboard.h"

/* The local console: the firmware framebuffer as a text terminal, and a
 * PS/2 or USB boot keyboard as input sources alongside the serial line.
 *
 * Output: console_feed takes every byte the serial line sends (through
 * serial_mirror) and updates the terminal model only; console_flush draws
 * the changed rows. The kernel flushes while it waits for input, so a
 * burst of output costs one redraw and drawing never runs from inside a
 * trap. Without a usable framebuffer both are no-ops.
 *
 * Input: console_key returns the next byte decoded from the keyboard, in
 * the same form a serial terminal would send, or -1. The keyboard is used
 * only when the firmware's FADT advertised an 8042 and the controller is
 * idle with the first port enabled and translating; it is never
 * reconfigured. */
enum console_display_state { CD_NONE, CD_REFUSED, CD_READY };
enum console_keyboard_state { CK_NOT_ADVERTISED, CK_NOT_PROBED, CK_REFUSED, CK_READY };
typedef struct {
    unsigned display, keyboard, cols, rows, width, height, cache;
    unsigned keyboard_irq; /* the controller raises IRQ1 (config bit 0) */
    uint8_t keyboard_config;
} console_status;

void console_init(const eidolon_handoff *);
const console_status *console_state(void);
void console_feed(uint8_t);
void console_flush(void);
int console_key(void);
/* Read whatever the controller holds (from the IRQ1 handler or a poll)
   into the text queue, or into the event queue while captured. */
void console_service(void);
unsigned console_usb_init(int (*outside_ram)(uint64_t,uint64_t));
int console_usb_keyboard(void);
/* How often the USB keyboard must be read, in ns; 0 without one. */
uint64_t console_usb_period_ns(void);
int console_keyboard_ready(void);
/* Text or a controller byte is waiting. */
int console_input_pending(void);
/* Capture: keys become events for a program instead of text for the line
   editor. Turning capture off drops queued events. */
void console_capture(int on);
int console_captured(void);
/* The next queued event: 1 and *out, or 0. */
int console_event(kbd_event *out);
void console_set_layout(unsigned layout);
unsigned console_layout(void);
#endif
