#include <stdint.h>
#include "fdt.h"
#include "hash.h"

enum { SBI_BASE = 0x10, SBI_DBCN = 0x4442434e };
static volatile uint64_t cleared_bss;

typedef struct { long error; unsigned long value; } sbi_ret;

static sbi_ret sbi(unsigned long eid, unsigned long fid, unsigned long arg) {
    register unsigned long a0 __asm__("a0") = arg;
    register unsigned long a1 __asm__("a1") = 0;
    register unsigned long a6 __asm__("a6") = fid;
    register unsigned long a7 __asm__("a7") = eid;
    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    return (sbi_ret){(long)a0, a1};
}

static void say(int dbcn, const char *p) {
    for (; *p; ++p) {
        if (dbcn)
            (void)sbi(SBI_DBCN, 2, (unsigned char)*p);
        else
            (void)sbi(1, 0, (unsigned char)*p); /* legacy console_putchar */
    }
}

static void hex(int dbcn, uint64_t n) {
    char out[17];
    for (unsigned i = 0; i < 16; ++i)
        out[i] = "0123456789abcdef"[(n >> (60u - 4u * i)) & 15u];
    out[16] = 0;
    say(dbcn, out);
}

static int hash_ok(void) {
    static const uint8_t data[] = { 'a', 'b', 'c' };
    static const uint8_t expect[] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad,
    };
    uint8_t actual[32];
    tw_hash(data, sizeof data, actual);
    for (unsigned i = 0; i < sizeof expect; ++i)
        if (actual[i] != expect[i]) return 0;
    return 1;
}

extern const uint8_t _start[];

void jh7110_main(uint64_t hart, uintptr_t fdt) {
    sbi_ret caps = sbi(SBI_BASE, 3, SBI_DBCN);
    const int dbcn = !caps.error && caps.value;
    sbi_ret spec = sbi(SBI_BASE, 0, 0);
    uintptr_t satp;
    __asm__ volatile ("csrr %0, satp" : "=r"(satp));
    say(dbcn, "eidolon: RV64 supervisor entry hart=0x");
    hex(dbcn, hart);
    say(dbcn, " image=0x");
    hex(dbcn, (uintptr_t)_start);
    say(dbcn, " fdt=0x");
    hex(dbcn, fdt);
    say(dbcn, "\n");
    if (satp || spec.error || spec.value < 2) {
        say(dbcn, "eidolon: unsupported supervisor handoff\n");
        return;
    }
    say(dbcn, "eidolon: SBI version=0x");
    hex(dbcn, spec.value);
    say(dbcn, dbcn ? " console=debug\n" : " console=legacy\n");
    if (fdt < 0x40000000ull || fdt > 0x240000000ull - (1u << 20) || (fdt & 7u)) {
        say(dbcn, "eidolon: invalid DTB pointer\n");
        return;
    }
    const enum vf2_profile profile = vf2_fdt_profile((const void *)fdt);
    switch (profile) {
        case VF2_V1_2A: say(dbcn, "eidolon: profile=visionfive-2-v1.2a\n"); break;
        case VF2_V1_3B: say(dbcn, "eidolon: profile=visionfive-2-v1.3b\n"); break;
        case VF2_VENDOR: say(dbcn, "eidolon: profile=visionfive-2-vendor\n"); break;
        case VF2_QEMU_VIRT: say(dbcn, "eidolon: profile=qemu-virt (surrogate)\n"); break;
        default: say(dbcn, "eidolon: unsupported or malformed DTB\n"); return;
    }
    if (cleared_bss || !hash_ok()) {
        say(dbcn, "eidolon: BSS or shared SHA-256 failed\n");
        return;
    }
    say(dbcn, "eidolon: BSS and shared SHA-256 OK\n");
    say(dbcn, "eidolon: RV64 supervisor boot OK\n");
}
