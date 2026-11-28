#include <stdint.h>
#include "cpu.h"
#include "serial.h"

#define BIT(n) (UINT32_C(1) << (n))
#define CR4_OSFXSR BIT(9)
#define CR4_OSXSAVE BIT(18)
#define CPUID_XSAVE BIT(26)
#define CPUID_OSXSAVE BIT(27)
#define CPUID_AVX BIT(28)
#define CPUID_AES BIT(25)
#define CPUID_AVX2 BIT(5)
#define XCR0_VECTOR (BIT(1) | BIT(2))

typedef struct { uint32_t a, b, c, d; } registers;
typedef struct { uint32_t max_leaf, features, features7, xstate; } capabilities;

static registers cpuid(uint32_t leaf, uint32_t subleaf) {
    registers r;
    __asm__ volatile("cpuid" : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d)
                     : "a"(leaf), "c"(subleaf));
    return r;
}

static capabilities discover(void) {
    capabilities r = {0, 0, 0, 0};
    r.max_leaf = cpuid(0, 0).a;
    if (r.max_leaf >= 1) r.features = cpuid(1, 0).c;
    if (r.max_leaf >= 7) r.features7 = cpuid(7, 0).b;
    if (r.max_leaf >= 0x0d && (r.features & CPUID_XSAVE)) r.xstate = cpuid(0x0d, 0).a;
    return r;
}

static bool avx_advertised(capabilities c) { return (c.features & CPUID_AVX) != 0; }
static bool avx2_advertised(capabilities c) { return (c.features7 & CPUID_AVX2) != 0; }

static bool avx2_usable_on_cpu(capabilities c) {
    return avx_advertised(c) && avx2_advertised(c) &&
           (c.features & CPUID_XSAVE) && (c.xstate & XCR0_VECTOR) == XCR0_VECTOR;
}

bool cpu_has_avx2_state_support(void) { return avx2_usable_on_cpu(discover()); }

void cpu_report(void) {
    capabilities c = discover();
    serial_write("EIDOLON_CPU_PROFILE max_basic=");
    serial_hex_width(c.max_leaf, 8);
    serial_write(" xsave=");
    serial_hex_width((c.features & CPUID_XSAVE) != 0, 1);
    serial_write(" avx=");
    serial_hex_width(avx_advertised(c), 1);
    serial_write(" avx2=");
    serial_hex_width(avx2_advertised(c), 1);
    serial_write(" xcr0_supported_low=");
    serial_hex_width(c.xstate, 8);
    serial_write(" aes=");
    serial_hex_width((c.features & CPUID_AES) != 0, 1);
    serial_write("\n");
}

void cpu_tuning_identity(void) {
    registers v = cpuid(0, 0), base = {0, 0, 0, 0}, ext = {0, 0, 0, 0};
    if (v.a >= 1) base = cpuid(1, 0);
    if (v.a >= 7) ext = cpuid(7, 0);
    serial_write("EIDOLON_TUNE_CPU ");
    const uint32_t ids[] = {v.b, v.d, v.c, base.a, base.c, base.d, ext.b, ext.c, ext.d};
    for (unsigned i = 0; i < sizeof(ids)/sizeof(ids[0]); ++i) serial_hex_width(ids[i], 8);
    serial_write("\n");
}

#if defined(EIDOLON_CPU_FIXTURE) || defined(EIDOLON_TUNE_VARIANT)


static uint64_t read_cr0(void) {
    uint64_t x;
    __asm__ volatile("mov %%cr0,%0" : "=r"(x));
    return x;
}

static uint64_t read_cr4(void) {
    uint64_t x;
    __asm__ volatile("mov %%cr4,%0" : "=r"(x));
    return x;
}

static void write_cr4(uint64_t x) {
    __asm__ volatile("mov %0,%%cr4" :: "r"(x) : "memory");
}

/* Only called after verifying CPUID.OSXSAVE, which tracks CR4.OSXSAVE. */
static uint64_t xgetbv0(void) {
    uint32_t lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((uint64_t)hi << 32) | lo;
}

static void xsetbv0(uint64_t x) {
    __asm__ volatile("xsetbv" :: "a"((uint32_t)x), "d"((uint32_t)(x >> 32)), "c"(0) : "memory");
}

bool cpu_vector_begin(cpu_vector_state *state, bool permit, const char **reason) {
    state->cr4_before = read_cr4();
    state->xcr0_before = state->enabled = 0;
    state->changed_cr4 = state->saved_xcr0 = false;
    if (!cpu_has_avx2_state_support()) *reason = "cpu-feature-missing";
    else if (!permit) *reason = "disabled-by-kernel-policy";
    else if (read_cr0() & (BIT(2) | BIT(3))) *reason = "cr0-blocks-vector-state";
    else {
        *reason = "osxsave-unavailable";
        write_cr4(state->cr4_before | CR4_OSFXSR | CR4_OSXSAVE);
        state->changed_cr4 = true;
        if (cpuid(1, 0).c & CPUID_OSXSAVE) {
            *reason = "xcr0-not-ready";
            state->xcr0_before = xgetbv0();
            state->saved_xcr0 = true;
            xsetbv0(state->xcr0_before | XCR0_VECTOR);
            state->enabled = xgetbv0();
            if ((state->enabled & XCR0_VECTOR) == XCR0_VECTOR) {
                *reason = "ready";
                return true;
            }
        }
    }
    return false;
}

bool cpu_vector_end(const cpu_vector_state *state) {
    bool restored = true;
    if (state->saved_xcr0) {
        xsetbv0(state->xcr0_before);
        restored = xgetbv0() == state->xcr0_before;
    }
    if (state->changed_cr4) write_cr4(state->cr4_before);
    return restored && read_cr4() == state->cr4_before;
}
#endif

#ifdef EIDOLON_CPU_FIXTURE
extern void cpu_avx2_xor32(uint8_t *dst, const uint8_t *left, const uint8_t *right);

bool cpu_dispatch_probe(bool permit_enable, bool *used_avx2) {
    cpu_vector_state state;
    const char *reason;
    const bool ready = cpu_vector_begin(&state, permit_enable, &reason);
    serial_write("EIDOLON_CPU_GATE permit=");
    serial_hex_width(permit_enable, 1);
    serial_write(" owned_xcr0=");
    serial_hex_width(state.enabled, 16);
    serial_write(" ready=");
    serial_hex_width(ready, 1);
    serial_write(" reason=");
    serial_write(reason);
    serial_write("\n");

    enum { length = 103 };
    _Alignas(32) uint8_t left[length + 2], right[length + 2], dst[length + 2];
    for (unsigned i = 0; i < length; ++i) {
        left[i + 1] = (uint8_t)(i * 17u + 3u);
        right[i + 1] = (uint8_t)((i * i + 91u) ^ (i >> 1));
        dst[i + 1] = 0;
    }
    dst[0] = 0x5a;
    dst[length + 1] = 0xa5;
    unsigned i = 0, blocks = 0;
    if (ready) {
        for (; length - i >= 32; i += 32, ++blocks)
            cpu_avx2_xor32(dst + i + 1, left + i + 1, right + i + 1);
    }
    for (; i < length; ++i) dst[i + 1] = left[i + 1] ^ right[i + 1];

    const bool restored = cpu_vector_end(&state);
    serial_write("EIDOLON_CPU_DISPATCH path=");
    serial_write(ready ? "avx2" : "scalar");
    serial_write(" blocks=");
    serial_hex_width(blocks, 2);
    serial_write(" restored=");
    serial_hex_width(restored, 1);
    serial_write(" bytes=");
    for (i = 0; i < sizeof(dst); ++i) serial_hex_width(dst[i], 2);
    serial_write("\n");
    bool valid = dst[0] == 0x5a && dst[length + 1] == 0xa5;
    for (i = 0; i < length; ++i) valid = valid && dst[i + 1] == (left[i + 1] ^ right[i + 1]);
    *used_avx2 = ready;
    return restored && valid;
}
bool cpu_dispatch_test(bool permit_enable) {
    bool avx2;
    return cpu_dispatch_probe(permit_enable, &avx2) && avx2;
}

#endif
