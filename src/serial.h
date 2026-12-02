#ifndef EIDOLON_SERIAL_H
#define EIDOLON_SERIAL_H
#include <stddef.h>
#include <stdint.h>

void serial_init(void);
/* Optional second consumer of every byte written, set by the kernel. */
extern void (*serial_mirror)(uint8_t);
/* Optional: return 1 to take a byte instead of sending it (the kernel log
   takes status lines and sends them back through serial_emit). */
extern int (*serial_capture)(uint8_t);
/* Send bytes past the capture hook ('\n' becomes CRLF). */
void serial_emit(const char *text, size_t n);
int serial_put_checked(uint8_t c);
void serial_write(const char *message);
void serial_hex(uint64_t value);
void serial_hex_width(uint64_t value, unsigned width);
#endif
