#include <stddef.h>
#include <stdint.h>
#include "cpu.h"
#include "serial.h"
#include "x86_io.h"
#include "tune_config.h"

extern void generated_xor(uint8_t *, const uint8_t *, const uint8_t *, size_t);
enum { MAX = 8213, SAMPLES = 5 };
_Alignas(64) static uint8_t left[MAX+2], right[MAX+2], out[MAX+2];

/* Portable independent oracle: never routed through generated code. */
static uint8_t scalar_byte(unsigned i, unsigned seed) {
    const uint8_t a = (uint8_t)(i * 17u + seed * 29u + 3u);
    const uint8_t b = (uint8_t)((i * i + 91u + seed * 7u) ^ (i >> 1));
    return (uint8_t)(a ^ b);
}
static void fill(unsigned seed) {
    for (unsigned i = 0; i < MAX; ++i) {
        left[i+1] = (uint8_t)(i * 17u + seed * 29u + 3u);
        right[i+1] = (uint8_t)((i * i + 91u + seed * 7u) ^ (i >> 1));
    }
}
static bool check(unsigned len, unsigned seed, uint64_t *digest) {
    fill(seed);
    for (unsigned i = 0; i < sizeof(out); ++i) out[i] = 0xa5;
    generated_xor(out + 1, left + 1, right + 1, len);
    for (unsigned i = 0; i < len; ++i) {
        if (out[i+1] != scalar_byte(i, seed)) return false;
        *digest = (*digest ^ out[i+1]) * UINT64_C(1099511628211);
    }
    if (out[0] != 0xa5) return false;
    for (unsigned i = len+1; i < sizeof(out); ++i)
        if (out[i] != 0xa5) return false;
    return true;
}
static uint64_t counter(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}
static void bench(const char *shape, size_t n, unsigned runs) {
    fill(5);
    generated_xor(out + 1, left + 1, right + 1, n);
    uint64_t samples[SAMPLES];
    for (unsigned j = 0; j < SAMPLES; ++j) {
        const uint64_t start = counter();
        for (unsigned i = 0; i < runs; ++i)
            generated_xor(out + 1, left + 1, right + 1, n);
        samples[j] = counter() - start;
    }
    serial_write("EIDOLON_TUNE_SAMPLES shape=");
    serial_write(shape);
    serial_write(" ticks=");
    for (unsigned j = 0; j < SAMPLES; ++j) {
        if (j) serial_write(",");
        serial_hex(samples[j]);
    }
    serial_write("\n");
}
/* Q35 fixture only. Bounded read of a one-byte fw_cfg item, no DMA/write.
 * https://www.qemu.org/docs/master/specs/fw_cfg.html */
static uint32_t fw_be(unsigned n) {
    uint32_t value = 0;
    while (n--) value = value * 256u + x86_in8(0x511);
    return value;
}
static unsigned benchmark_mode(void) {
    x86_out16(0x510, 0);
    if (fw_be(4) != UINT32_C(0x51454d55)) return 0; /* QEMU */
    x86_out16(0x510, 0x19);
    unsigned count = fw_be(4);
    if (count > 128) return 0;
    static const char target[] = "opt/eidolon/tune-mode";
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t length = fw_be(4);
        const unsigned selector = fw_be(2);
        (void)fw_be(2);
        bool match = true;
        for (unsigned j = 0; j < 56; ++j) {
            uint8_t ch = x86_in8(0x511);
            if (j < sizeof(target) && ch != (uint8_t)target[j]) match = false;
        }
        if (match && length == 1 && selector >= 0x20 && selector < 0x4000) {
            x86_out16(0x510, (uint16_t)selector);
            return x86_in8(0x511);
        }
    }
    return 0;
}
void tune_run(void) {
    const unsigned mode = benchmark_mode();
    if (mode != 't' && mode != 's' && mode != 'b') {
        serial_write("EIDOLON_TUNE_BAD_MODE\n");
        return;
    }
    cpu_vector_state vector;
    const char *reason = "scalar";
    if (TUNE_AVX2 && !cpu_vector_begin(&vector, true, &reason)) {
        const bool restored = cpu_vector_end(&vector);
        serial_write("EIDOLON_TUNE_REFUSE reason=");
        serial_write(restored ? reason : "restore");
        serial_write("\n");
        return;
    }
    uint64_t digest = UINT64_C(14695981039346656037);
    if (mode != 't') {
        const bool small = mode == 's';
        bool valid = check(small ? 23 : 8191, 71, &digest);
        if (TUNE_AVX2) valid = cpu_vector_end(&vector) && valid;
        serial_write(valid ? "EIDOLON_TUNE_REPLAY shape=" : "EIDOLON_TUNE_FAILED shape=");
        serial_write(small ? "short" : "bulk");
        serial_write(" variant=");
        serial_write(TUNE_ID);
        serial_write(" digest=");
        serial_hex(digest);
        serial_write("\n");
        return;
    }
    const unsigned sizes[] = {0, 1, 7, 15, 31, 32, 33, 63, 64, 95, 129, 257, 8191, MAX};
    bool valid = true;
    for (unsigned k = 0; k < sizeof(sizes)/sizeof(sizes[0]); ++k)
        valid = check(sizes[k], 11 + k, &digest) && valid;
    if (valid) {
        bench("short", 23, 512);
        bench("bulk", 8191, 16);
    }
    if (TUNE_AVX2) valid = cpu_vector_end(&vector) && valid;
    serial_write(valid ? "EIDOLON_TUNE_OK variant=" : "EIDOLON_TUNE_FAILED variant=");
    serial_write(TUNE_ID);
    serial_write(" digest=");
    serial_hex(digest);
    serial_write("\n");
}
