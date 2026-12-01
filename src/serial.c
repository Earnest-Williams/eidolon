#include "serial.h"
#include "x86_io.h"

enum { COM1 = 0x3f8, LINE_STATUS = 5 };

void serial_init(void) {
    x86_out8(COM1 + 3, 0x03); /* 8N1, DLAB clear before touching the IRQ register. */
    x86_out8(COM1 + 1, 0x00);
    x86_out8(COM1 + 3, 0x83);
    x86_out8(COM1 + 0, 0x01); /* 115200 baud at the standard base frequency. */
    x86_out8(COM1 + 1, 0x00);
    x86_out8(COM1 + 3, 0x03);
    x86_out8(COM1 + 2, 0x07); /* Enable and clear FIFOs. */
    x86_out8(COM1 + 4, 0x03);
}

void (*serial_mirror)(uint8_t);
int (*serial_capture)(uint8_t);

static int emit(uint8_t c) {
    /* Other consumers (a screen) see every byte sent, even when no serial
       line is connected. */
    if (serial_mirror) serial_mirror(c);
    for (unsigned poll = 0; poll < 1000000; ++poll) {
        if (x86_in8(COM1 + LINE_STATUS) & 0x20) {
            x86_out8(COM1, c);
            return 1;
        }
        __asm__ volatile ("pause");
    }
    return 0;
}

static int put(uint8_t c) {
    /* A byte the kernel log takes is sent later, by the log's sink. */
    if (serial_capture && serial_capture(c)) return 1;
    return emit(c);
}

void serial_emit(const char *text, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (text[i] == '\n') emit('\r');
        emit((uint8_t)text[i]);
    }
}

int serial_put_checked(uint8_t c) {
    return (c != '\n' || put('\r')) && put(c);
}

void serial_write(const char *message) {
    for (; *message; ++message) {
        if (*message == '\n') put('\r');
        put((uint8_t)*message);
    }
}

void serial_hex_width(uint64_t value, unsigned width) {
    if (width > 16) width = 16;
    static const char digits[] = "0123456789abcdef";
    for (unsigned nibble = width; nibble > 0; --nibble)
        put((uint8_t)digits[(value >> ((nibble - 1) * 4)) & 15]);
}

void serial_hex(uint64_t value) {
    serial_hex_width(value, 16);
}
