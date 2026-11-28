#include <stdint.h>
#include "hash.h"

#define R16(a) (*(volatile uint16_t *)(uintptr_t)(a))
#define R32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define RGB(r,g,b) ((r) | ((g) << 5) | ((b) << 10))
enum {
    IO = 0x04000000u, VIDEO = 0x06000000u, EWRAM = 0x02000000u,
    BG = RGB(2, 4, 8), PANEL = RGB(5, 8, 13), LINE = RGB(9, 15, 23),
    WHITE = RGB(30, 31, 31), MUTED = RGB(21, 24, 29),
    GREEN = RGB(9, 31, 21), RED = RGB(31, 11, 15), GOLD = RGB(31, 24, 9),
};

static volatile uint32_t cleared_bss;
extern uint32_t agb_interwork(uint32_t a, uint32_t b);

/* Original 5x7 glyphs; rows stored in the low five bits (space is implicit). */
static const uint8_t font['Z'-'0'+1][7] = {
    ['0'-'0']={14,17,19,21,25,17,14}, ['1'-'0']={4,12,4,4,4,4,14},
    ['2'-'0']={14,17,1,2,4,8,31}, ['3'-'0']={30,1,1,14,1,1,30},
    ['4'-'0']={2,6,10,18,31,2,2}, ['5'-'0']={31,16,16,30,1,1,30},
    ['6'-'0']={14,16,16,30,17,17,14}, ['7'-'0']={31,1,2,4,8,8,8},
    ['8'-'0']={14,17,17,14,17,17,14}, ['9'-'0']={14,17,17,15,1,1,14},
    ['A'-'0']={14,17,17,31,17,17,17}, ['B'-'0']={30,17,17,30,17,17,30},
    ['C'-'0']={14,17,16,16,16,17,14}, ['D'-'0']={30,17,17,17,17,17,30},
    ['E'-'0']={31,16,16,30,16,16,31}, ['F'-'0']={31,16,16,30,16,16,16},
    ['G'-'0']={14,17,16,23,17,17,15}, ['H'-'0']={17,17,17,31,17,17,17},
    ['I'-'0']={14,4,4,4,4,4,14}, ['J'-'0']={7,2,2,2,18,18,12},
    ['K'-'0']={17,18,20,24,20,18,17}, ['L'-'0']={16,16,16,16,16,16,31},
    ['M'-'0']={17,27,21,21,17,17,17}, ['N'-'0']={17,25,21,19,17,17,17},
    ['O'-'0']={14,17,17,17,17,17,14}, ['P'-'0']={30,17,17,30,16,16,16},
    ['Q'-'0']={14,17,17,17,21,18,13}, ['R'-'0']={30,17,17,30,20,18,17},
    ['S'-'0']={15,16,16,14,1,1,30}, ['T'-'0']={31,4,4,4,4,4,4},
    ['U'-'0']={17,17,17,17,17,17,14}, ['V'-'0']={17,17,17,17,17,10,4},
    ['W'-'0']={17,17,17,21,21,21,10}, ['X'-'0']={17,17,10,4,10,17,17},
    ['Y'-'0']={17,17,10,4,4,4,4}, ['Z'-'0']={31,1,2,4,8,16,31},
};

static void rect(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t c) {
    for (unsigned j = 0; j < h; ++j) {
        volatile uint16_t *p = (volatile uint16_t *)(uintptr_t)VIDEO + (y + j) * 240 + x;
        for (unsigned i = 0; i < w; ++i) p[i] = c;
    }
}

static void text(unsigned x, unsigned y, unsigned s, const char *p, uint16_t color) {
    for (; *p; ++p, x += 6 * s) {
        if (*p < '0' || *p > 'Z') continue;
        for (unsigned j = 0; j < 7; ++j)
            for (unsigned i = 0; i < 5; ++i)
                if (font[*p - '0'][j] & (16u >> i))
                    rect(x + i * s, y + j * s, s, s, color);
    }
}

static int ram_check(void) {
    volatile uint32_t *const first = (volatile uint32_t *)(uintptr_t)EWRAM;
    volatile uint32_t *const last = (volatile uint32_t *)(uintptr_t)(EWRAM + 256 * 1024 - 4);
    const uint32_t a = *first, b = *last;
    *first = 0x55aa13ecu;
    *last = 0x93ca57b1u;
    const int ok = *first == 0x55aa13ecu && *last == 0x93ca57b1u;
    *last = b;
    *first = a;
    return ok;
}

static int hash_check(void) {
    static const uint8_t input[] = {'a','b','c'};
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

static void row(unsigned y, const char *label, int ok) {
    rect(14, y - 2, 212, 12, PANEL);
    text(19, y, 1, label, WHITE);
    rect(175, y - 2, 3, 12, ok ? GREEN : RED);
    text(185, y, 1, ok ? "PASS" : "FAIL", ok ? GREEN : RED);
}

void agb_main(void) {
    R16(IO) = 0x0080;                 /* forced blank */
    R16(IO + 0x0c) = 0;              /* BG2 priority and misc. */
    R16(IO + 0x20) = 0x100;          /* BG2 affine identity */
    R16(IO + 0x22) = 0;
    R16(IO + 0x24) = 0;
    R16(IO + 0x26) = 0x100;
    R32(IO + 0x28) = 0;
    R32(IO + 0x2c) = 0;
    R16(IO + 0x50) = 0;              /* disable color effects */

    const int cpu = agb_interwork(5, 7) == 0x56;
    const int ram = cleared_bss == 0 && ram_check();
    const int sha = hash_check();
    const int ok = cpu && ram && sha;
    rect(0, 0, 240, 160, BG);
    rect(0, 0, 240, 4, ok ? GREEN : RED);
    text(14, 14, 3, "EIDOLON", WHITE);
    text(14, 44, 1, "NINTENDO AGB   ARM7TDMI", MUTED);
    rect(14, 57, 212, 1, LINE);
    row(66, "ARM THUMB SWITCH", cpu);
    row(82, "IWRAM AND EWRAM", ram);
    row(98, "SHARED SHA256", sha);
    text(14, 119, 2, ok ? "BOOT OK" : "BOOT FAILED", ok ? GREEN : RED);
    text(14, 144, 1, ok ? "PRESS A TO TEST KEYPAD" : "SEED STOPPED", GOLD);
    R16(IO) = 0x0403;                /* Mode 3, BG2 enabled */
    if (ok) {
        while (!(R16(IO + 0x130) & 1)) {} /* wait for release then new A press */
        while (R16(IO + 0x130) & 1) {}
        while (R16(IO + 6) >= 160) {}
        while (R16(IO + 6) < 160) {}
        rect(14, 143, 212, 9, BG);
        text(14, 144, 1, "A BUTTON RECEIVED", GREEN);
    }
    for (;;) __asm__ volatile ("" ::: "memory");
}
