/* ESP32-C3 board adaptation, using UART0 configured by the ROM bootloader. */
#include <stdint.h>
#include "board.h"

#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))

const char rv32_board_name[] = "esp32c3";

int rv32_board_init(void) {
    /* The ROM leaves RTC watchdogs armed during flash handoff. Clear the RTC
       WDT enable (bit 31) and disable the super watchdog (bit 30). */
    REG(0x600080a8u) = 0x50d83aa1u;
    REG(0x60008090u) &= ~(1u << 31);
    REG(0x600080a8u) = 0;
    REG(0x600080b0u) = 0x8f1d312au;
    REG(0x600080acu) |= 1u << 30;
    REG(0x600080b0u) = 0;
    __asm__ volatile ("fence iorw, iorw" ::: "memory");
    return 1;
}

int rv32_board_putc(unsigned char byte) {
    for (unsigned poll = 0; poll < 1000000; ++poll) {
        uint32_t fill = (REG(0x6000001cu) >> 16) & 0x3ffu;
        if (fill < 128u) {
            REG(0x60000000u) = byte;
            return 1;
        }
    }
    return 0;
}
