#include <stdint.h>
#include "hash.h"

#define REG(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
enum {
    CM_PER_GPIO1 = 0x44e000ac, CM_WKUP_UART0 = 0x44e004b4, CM_WKUP_WDT1 = 0x44e004d4,
    UART0 = 0x44e09000, CONTROL = 0x44e10000, WDT1 = 0x44e35000,
    GPIO1 = 0x4804c000, USR0 = 1u << 21,
};
static volatile uint32_t cleared_bss;
static volatile uint32_t loaded_data = 0x4549444fu;

static int wait_reg(unsigned addr, uint32_t mask, uint32_t want) {
    for (unsigned i = 0; i < 200000; ++i) {
        if ((REG(addr) & mask) == want) return 1;
    }
    return 0;
}

static int clock_on(unsigned addr) {
    REG(addr) = (REG(addr) & ~3u) | 2u;
    return wait_reg(addr, (3u << 16) | 3u, 2u); /* IDLEST functional, explicit enable */
}

static int stop_watchdog(void) {
    if (!clock_on(CM_WKUP_WDT1) || !wait_reg(WDT1 + 0x34, 1u << 4, 0))
        return 0;
    REG(WDT1 + 0x48) = 0xaaaa;
    if (!wait_reg(WDT1 + 0x34, 1u << 4, 0)) return 0;
    REG(WDT1 + 0x48) = 0x5555;
    return wait_reg(WDT1 + 0x34, 1u << 4, 0);
}

static int uart_init(void) {
    if (!clock_on(CM_WKUP_UART0)) return 0;
    REG(CONTROL + 0x974) = 0; /* UART0 TXD, mux mode 0 */
    REG(UART0 + 0x54) = 2; /* soft reset */
    if (!wait_reg(UART0 + 0x58, 1, 1)) return 0;

    REG(UART0 + 0x20) = 7; /* MDR1 disabled */
    REG(UART0 + 0x0c) = 0x80; /* configuration mode A */
    REG(UART0 + 0x00) = 26; /* DLL, 48 MHz / (16 * 26) */
    REG(UART0 + 0x04) = 0; /* DLH */
    REG(UART0 + 0x0c) = 3; /* operational mode, 8N1 */
    REG(UART0 + 0x20) = 0; /* MDR1 UART 16x */
    /* Allow MDR1 to settle before access; at least 16 us even at 1 GHz. */
    for (unsigned i = 0; i < 16384; ++i) __asm__ volatile ("nop");
    REG(UART0 + 0x08) = 0x07; /* FIFO enable and clear */
    return wait_reg(UART0 + 0x14, 0x21, 0x20);
}

static void park(void) {
    __asm__ volatile ("dsb");
    for (;;) __asm__ volatile ("wfi");
}

static void say(const char *p) {
    for (; *p; ++p) {
        if (!wait_reg(UART0 + 0x14, 0x20, 0x20)) park();
        REG(UART0) = (uint8_t)*p;
    }
}

static void hex(uint32_t n) {
    char out[9];
    for (unsigned i = 0; i < 8; ++i)
        out[i] = "0123456789abcdef"[(n >> (28u - 4u * i)) & 15u];
    out[8] = 0;
    say(out);
}

static int hash_ok(void) {
    const uint8_t input[] = {'a','b','c'};
    static const uint8_t expected[] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad,
    };
    uint8_t digest[32];
    tw_hash(input, sizeof input, digest);
    for (unsigned i = 0; i < sizeof expected; ++i)
        if (digest[i] != expected[i]) return 0;
    return 1;
}

static int success_led(void) {
    if (!clock_on(CM_PER_GPIO1)) return 0;
    REG(CONTROL + 0x854) = 7; /* gpmc_a5 -> GPIO1_21, BeagleBone Black USR0 */
    REG(GPIO1 + 0x194) = USR0; /* SETDATAOUT */
    REG(GPIO1 + 0x134) &= ~USR0; /* OE is active-low */
    return 1;
}

static void fail(const char *why) {
    say(why);
    park();
}

void am3358_main(void) {
    const int watchdog_ok = stop_watchdog();
    if (!uart_init()) park();
    say("eidolon: AM335x SRAM entry\r\n");
    if (!watchdog_ok) fail("eidolon: watchdog stop failed\r\n");

    uint32_t midr, isar0;
    __asm__ volatile ("mrc p15, 0, %0, c0, c0, 0" : "=r"(midr));
    __asm__ volatile ("mrc p15, 0, %0, c0, c2, 0" : "=r"(isar0));
    const uint32_t device = REG(CONTROL + 0x600);
    say("eidolon: midr=0x");
    hex(midr);
    say(" isar0=0x");
    hex(isar0);
    say(" device=0x");
    hex(device);
    say("\r\n");
    if ((midr & 0xff00fff0u) != 0x4100c080u || (device & 0x0fffffffu) != 0x0b94402fu)
        fail("eidolon: unsupported CPU or SoC\r\n");
    if (cleared_bss || loaded_data != 0x4549444fu) fail("eidolon: bad startup memory\r\n");
    if (!hash_ok()) fail("eidolon: shared hash failed\r\n");
    say("eidolon: startup memory and shared SHA-256 OK\r\n");
    if (!success_led()) fail("eidolon: GPIO1 clock failed\r\n");
    say("eidolon: AM3358 boot OK\r\n");
    park();
}
