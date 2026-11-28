/* A tiny plain-RV32I boot payload. MMIO is the companion RTL test fixture. */
#include <stdint.h>
#include "hash.h"

#define MMIO32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define CONSOLE 0x10000000u
#define STATUS 0x10000004u
#define SHA_TRACE 0x10000008u

static volatile uint32_t had_booted;
static volatile uint32_t byte_lanes;

static void say(const char *s) {
    for (; *s; ++s)
        MMIO32(CONSOLE) = (unsigned char)*s;
}

static void finish(uint32_t status) {
    MMIO32(STATUS) = status;
}

static int hash_ok(void) {
    static const uint8_t input[] = {'a', 'b', 'c'};
    static const volatile uint8_t expected[] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad,
    };
    uint8_t actual[32];
    tw_hash(input, sizeof input, actual);
    for (unsigned i = 0; i < sizeof expected; ++i)
        if (actual[i] != expected[i]) return 0;
    return 1;
}

void serv_kernel_main(void) {
    say("eidolon: SERV RV32I reset entry\n");
    if (had_booted || byte_lanes) {
        say("eidolon: BSS failed\n");
        finish(2);
        return;
    }
    /* Writes four independent lanes on the data bus; reset must clear them. */
    volatile unsigned char *lanes = (volatile unsigned char *)&byte_lanes;
    lanes[0] = 0x44;
    lanes[1] = 0x33;
    lanes[2] = 0x22;
    lanes[3] = 0x11;
    if (byte_lanes != 0x11223344u || lanes[1] != 0x33) {
        say("eidolon: SRAM byte lanes failed\n");
        finish(3);
        return;
    }
    say("eidolon: BSS and SRAM byte lanes OK\n");
    MMIO32(SHA_TRACE) = 1;
    const int sha = hash_ok();
    MMIO32(SHA_TRACE) = 2;
    if (!sha) {
        say("eidolon: shared SHA-256 failed\n");
        finish(4);
        return;
    }
    say("eidolon: shared SHA-256 OK\n");
    had_booted = 0xdecafbadu;
    say("eidolon: SERV boot OK\n");
    finish(1);
}
