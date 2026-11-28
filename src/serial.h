#ifndef EIDOLON_SERIAL_H
#define EIDOLON_SERIAL_H
#include <stdint.h>

void serial_init(void);
int serial_put_checked(uint8_t c);
void serial_write(const char *message);
void serial_hex(uint64_t value);
void serial_hex_width(uint64_t value, unsigned width);
#endif
