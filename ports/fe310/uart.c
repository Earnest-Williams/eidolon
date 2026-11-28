#include <stdint.h>
#include "board.h"

#define REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

enum {
    UART0 = 0x10013000u, GPIO0 = 0x10012000u,
    UART_TXDATA = UART0 + 0x00, UART_TXCTRL = UART0 + 0x08,
    UART_IE = UART0 + 0x10, UART_DIV = UART0 + 0x18,
    GPIO_IOF_EN = GPIO0 + 0x38, GPIO_IOF_SEL = GPIO0 + 0x3c,
    GPIO_TX0 = 1u << 17,
};

#ifndef FE310_UART_INPUT_HZ
#define FE310_UART_INPUT_HZ 16000000u
#endif
enum { UART_DIVISOR = (FE310_UART_INPUT_HZ + 57600u) / 115200u };
_Static_assert(UART_DIVISOR > 0 && UART_DIVISOR <= 65536u, "UART divider outside hardware range");

const char rv32_board_name[] = "sifive-fe310";

int rv32_board_init(void) {
    REG32(UART_IE) = 0;
    REG32(UART_TXCTRL) = 0;
    REG32(UART_DIV) = UART_DIVISOR - 1u;
    REG32(GPIO_IOF_SEL) &= ~GPIO_TX0; /* GPIO17 IOF0 = UART0 TX */
    REG32(GPIO_IOF_EN) |= GPIO_TX0;
    REG32(UART_TXCTRL) = 1; /* TX enabled, one stop bit */
    return 1;
}

int rv32_board_putc(unsigned char byte) {
    for (unsigned n = 0; n < 100000u; ++n) {
        if (!(REG32(UART_TXDATA) & (1u << 31))) {
            REG32(UART_TXDATA) = byte;
            return 1;
        }
    }
    return 0;
}
