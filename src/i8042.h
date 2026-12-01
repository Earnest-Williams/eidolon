#ifndef EIDOLON_I8042_H
#define EIDOLON_I8042_H
#include <stdint.h>
/* The includer provides x86_in8 and x86_out8 (real port I/O, or the host
   test's fakes). */

/* Firmware advertises the controller, but may not have left the first
 * port enabled and translated. Inspect its config, never reconfigure it.
 * All controller waits are bounded; no controller access on absent ACPI bit. */
static inline int i8042_ready_config(uint8_t *config) {
    unsigned drained=0;
    unsigned idle=0;
    for (unsigned i=0; i<10000; ++i) {
        const uint8_t v=x86_in8(0x64);
        if (v==0xff) return 0;
        if (v&1) {
            if (++drained>64) return 0;
            (void)x86_in8(0x60);
            continue;
        }
        if (!(v&2)) { idle=1; break; }
        __asm__ volatile("pause");
    }
    if (!idle) return 0;
    x86_out8(0x64,0x20); /* read controller configuration byte */
    for (unsigned i=0; i<10000; ++i) {
        const uint8_t v=x86_in8(0x64);
        if (v==0xff) return 0;
        if (v&1) {
            const uint8_t c=x86_in8(0x60);
            if (v&0xe0) continue; /* AUX, timeout or parity */
            if (config) *config=c;
            return (c&0xd8)==0x40;
        }
        __asm__ volatile("pause");
    }
    return 0;
}
static inline int i8042_ready(void) { return i8042_ready_config(0); }
#endif
