#include <stdint.h>
#include "hash.h"

#define REG(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
enum {
    SYSINFO = 0x40000000u, CLOCKS = 0x40008000u, RESETS = 0x4000c000u,
    IO = 0x40014000u, XOSC = 0x40024000u,
    UART = 0x40034000u, TIMER = 0x40054000u, WATCHDOG = 0x40058000u,
    BOOT_RESETS = (1u << 5) | (1u << 8) | (1u << 21) | (1u << 22),
    LED = 1u << 25,
};
/* SIO addresses lie outside the range of int. */
#define SIO UINT32_C(0xd0000000)

static volatile uint32_t cleared_bss;
static volatile uint32_t loaded_data = 0x4549444fu;

static int wait_mask(unsigned address, uint32_t mask) {
    for (unsigned i = 0; i < 1000000; ++i)
        if ((REG(address) & mask) == mask) return 1;
    return 0;
}

static void park(void) {
    for (;;) __asm__ volatile ("wfi");
}

static void write_text(const char *p) {
    for (; *p; ++p) {
        unsigned i = 0;
        while (REG(UART + 0x18) & (1u << 5))
            if (++i == 1000000) park();
        REG(UART) = (uint8_t)*p;
    }
}

static void write_hex(uint32_t n) {
    char out[9];
    for (unsigned i = 0; i < 8; ++i)
        out[i] = "0123456789abcdef"[(n >> (28u - i * 4u)) & 15u];
    out[8] = 0;
    write_text(out);
}

static void fail(const char *why) {
    write_text(why);
    park();
}

static int selftest_hash(void) {
    static const uint8_t input[] = {'a','b','c'};
    static const uint8_t expected[] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad,
    };
    uint8_t digest[32];
    tw_hash(input, sizeof input, digest);
    for (unsigned i = 0; i < sizeof expected; ++i)
        if (expected[i] != digest[i]) return 0;
    return 1;
}

static int delay_us(uint32_t us) {
    uint32_t start = REG(TIMER + 0x28);
    for (unsigned i = 0; i < 1000u + us * 4u; ++i)
        if ((uint32_t)(REG(TIMER + 0x28) - start) >= us) return 1;
    return 0;
}

void rp2040_main(void) {
    /* Unreleased core 1 stays with the ROM. */
    if (REG(SIO) != 0) park();

    /* Pico board contract: 12 MHz crystal. No PLL or USB stack required. */
    REG(XOSC + 0x0c) = 47;
    REG(XOSC) = 0xfab000u | 0xaa0u;
    if (!wait_mask(XOSC + 4, 1u << 31)) park();
    REG(CLOCKS + 0x30) = 2; /* clk_ref = XOSC */
    if (!wait_mask(CLOCKS + 0x38, 1u << 2)) park();
    REG(CLOCKS + 0x3c) = 0; /* clk_sys = clk_ref */
    if (!wait_mask(CLOCKS + 0x44, 1)) park();
    REG(CLOCKS + 0x48) = (1u << 11) | (4u << 5); /* clk_peri = XOSC */
    REG(WATCHDOG) = 0; /* do not inherit a pending watchdog from the handoff */
    REG(WATCHDOG + 0x2c) = (1u << 9) | 12u; /* timer tick = 1 MHz */

    REG(RESETS + 0x3000) = BOOT_RESETS; /* atomic clear */
    if (!wait_mask(RESETS + 8, BOOT_RESETS)) park();
    REG(IO + 4) = 2; /* Pico GP0 = UART0 TX */
    REG(UART + 0x30) = 0;
    REG(UART + 0x24) = 6;
    REG(UART + 0x28) = 33; /* 12 MHz, 115200 baud */
    REG(UART + 0x2c) = 0x70; /* 8N1, FIFO */
    REG(UART + 0x30) = 0x101; /* UARTEN | TXE */
    write_text("eidolon: rp2040 SRAM entry\r\n");

    const uint32_t chip = REG(SYSINFO);
    write_text("eidolon: chip=0x");
    write_hex(chip);
    write_text("\r\n");
    if (((chip >> 12) & 0xffffu) != 2)
        fail("eidolon: unsupported chip\r\n");
    if (cleared_bss || loaded_data != 0x4549444fu)
        fail("eidolon: bad startup memory\r\n");
    if (!selftest_hash()) fail("eidolon: shared hash failed\r\n");
    write_text("eidolon: startup memory and shared SHA-256 OK\r\n");
    if (!delay_us(50)) fail("eidolon: timer stalled\r\n");
    write_text("eidolon: RP2040 boot OK\r\n");

    REG(IO + 25 * 8 + 4) = 5; /* GP25 = SIO on original Pico */
    REG(SIO + 0x18) = LED; /* GPIO_OUT_CLR */
    REG(SIO + 0x24) = LED; /* GPIO_OE_SET */
    for (;;) {
        REG(SIO + 0x1c) = LED; /* GPIO_OUT_XOR */
        if (!delay_us(250000)) fail("eidolon: timer stalled\r\n");
    }
}
