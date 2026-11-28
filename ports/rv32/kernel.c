#include <stdint.h>
#include "board.h"
#include "hash.h"
#ifdef EIDOLON_PORTABLE
#include "vm.h"
#endif

static volatile uint32_t cleared_bss;
#ifdef EIDOLON_FE310_RECIPE
#include "recipe.h"
static const struct recipe multiply_recipes[] = {
#include "fe310_recipes.h"
};
/* The successor binding is a RAM artifact, not a rewrite of XIP flash. */
static volatile struct recipe_plan learned;
#endif

static void park(void) {
    for (;;) __asm__ volatile ("wfi");
}

static void say(const char *s) {
    for (; *s; ++s)
        if (!rv32_board_putc((unsigned char)*s)) park();
}

static void hex32(uint32_t n) {
    char b[9];
    for (unsigned i = 0; i < 8; ++i)
        b[i] = "0123456789abcdef"[(n >> (28u - 4u * i)) & 15u];
    b[8] = 0;
    say(b);
}

static void fail(const char *s) {
    say(s);
    park();
}

extern uint32_t rv32_mul(uint32_t, uint32_t);

extern uint32_t rv32_soft_mul(uint32_t, uint32_t);

static int mul_check(unsigned use_m) {
    /* Independent constants, including low-word wrap and high-bit operands. */
    static const uint32_t tests[5][3] = {
        {0, 0xfedcba98u, 0}, {317, 331, 104927},
        {0x00010001u, 0x00010001u, 0x00020001u},
        {0x80000001u, 3, 0x80000003u},
        {0xffffffffu, 0xffffffffu, 1},
    };
    uint32_t (*const multiply)(uint32_t, uint32_t) = use_m ? rv32_mul : rv32_soft_mul;
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; ++i)
        if (multiply(tests[i][0], tests[i][1]) != tests[i][2]) return 0;
    return 1;
}

static int hash_check(void) {
    static const uint8_t input[] = {'a', 'b', 'c'};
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

void rv32_kernel_main(void) {
    if (!rv32_board_init()) park();
    say("eidolon: RV32 entry board=");
    say(rv32_board_name);
    say("\r\n");

    uint32_t misa, hart;
    __asm__ volatile ("csrr %0, misa" : "=r"(misa));
    __asm__ volatile ("csrr %0, mhartid" : "=r"(hart));
    say("eidolon: misa=0x");
    hex32(misa);
    say(" hart=0x");
    hex32(hart);
    say("\r\n");

    if (cleared_bss) fail("eidolon: BSS failed\r\n");
    if (!hash_check()) fail("eidolon: shared SHA-256 failed\r\n");
    say("eidolon: BSS and shared SHA-256 OK\r\n");
    /* misa=0 is allowed; that means no positive evidence for using M. */
    unsigned use_m = !!(misa & (1u << ('M' - 'A')));
#ifdef RV32_TEST_HIDE_M
    use_m = 0;
#endif
#ifdef EIDOLON_FE310_RECIPE
    const int native_ok = use_m && mul_check(1);
    if (!mul_check(0)) fail("eidolon: fallback self-test failed\r\n");
    uint8_t facts[FACT_COUNT] = {UNKNOWN, UNKNOWN, UNKNOWN};
    facts[FACT_M] = use_m ? (native_ok ? VERIFIED : FAILED) : (misa ? ABSENT : UNKNOWN);
    for (unsigned i = 0; i < sizeof(multiply_recipes)/sizeof(multiply_recipes[0]); ++i) {
        struct recipe_plan plan;
        if (!recipe_match(&multiply_recipes[i], facts, 0, 0, &plan)) continue;
        learned.cpu = plan.cpu;
        learned.portable = plan.portable;
        for (unsigned j = 0; j < sizeof(plan.key); ++j) learned.key[j] = plan.key[j];
        break;
    }
    if (!learned.cpu) fail("eidolon: no recipe\r\n");
    use_m = learned.cpu == PROFILE_NATIVE;
    say(use_m ? "EIDOLON_FE310_RECIPE binding=M key=" :
                "EIDOLON_FE310_RECIPE binding=software key=");
    for (unsigned i = 0; i < sizeof(learned.key); ++i) {
        const unsigned byte = learned.key[i];
        const char pair[] = {"0123456789abcdef"[byte >> 4], "0123456789abcdef"[byte & 15], 0};
        say(pair);
    }
    say("\r\n");
#endif
    if (!mul_check(use_m)) fail("eidolon: multiply self-test failed\r\n");
    say(use_m ? "eidolon: multiply=M verified\r\n" : "eidolon: multiply=software verified\r\n");
#ifdef EIDOLON_PORTABLE
    const struct eid_port host = { EID_PORT_CONSOLE, rv32_board_putc,
                                   use_m ? rv32_mul : rv32_soft_mul };
    say("EIDOLON_PORTABLE_BEGIN\n");
    if (eid_port_run_demo(&host) != EID_PORT_OK) fail("EIDOLON_PORTABLE_FAIL\n");
    say("EIDOLON_PORTABLE_OK\n");
#endif
    say("eidolon: RV32 boot OK\r\n");
    park();
}
