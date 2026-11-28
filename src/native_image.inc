#include "native_xor.h"
extern const volatile uint8_t eid_native_marker[NX_PREFIX];
extern void eid_native_xor64(uint8_t *, const uint8_t *, const uint8_t *);

static const volatile uint8_t *loaded_code(void) {
    /* Labels are adjacent in the same assembly text section. Reading the
     * entrypoint bytes via the implementation-defined code address is x64-only. */
    return (const volatile uint8_t *)(uintptr_t)&eid_native_xor64;
}
static void native_lower(unsigned len, unsigned kind, unsigned fault,
                         uint8_t code_hash[TRIAL_ID_BYTES]) {
    if (len < NX_PREFIX+NX_POOL || kind > NX_AVX2) halt("native-pool-size");
    unsigned pool = 0;
    for (unsigned i = 0; i <= len - NX_PREFIX - NX_POOL; ++i) {
        unsigned j = 0;
        while (j < NX_PREFIX && pe[i+j] == eid_native_marker[j]) ++j;
        if (j != NX_PREFIX) continue;
        if (pool) halt("native-pool-duplicate");
        pool = i+NX_PREFIX;
    }
    if (!pool) halt("native-pool-missing");
    const volatile uint8_t *mapped = loaded_code();
    for (unsigned i = 0; i < NX_POOL; ++i)
        if (pe[pool+i] != mapped[i]) halt("native-parent-bytes");
    const unsigned used = nx_emit(pe+pool, kind, !!kind && fault == 2);
    tw_hash(pe+pool, NX_POOL, code_hash);
    if (kind) {
        if (!used || used > NX_POOL) halt("native-encoder");
        serial_write("EIDOLON_NATIVE_EMIT kind=");
        serial_write(kind == NX_AVX2 ? "avx2" : "scalar");
        serial_write(" bytes=");
        serial_hex_width(used, 2);
        serial_write(" pool-sha256=");
        digest(code_hash);
        serial_write("\n");
    }
}

static bool native_bytes(unsigned kind, unsigned fault, const uint8_t *wanted) {
    const volatile uint8_t *mapped = loaded_code();
    uint8_t bytes[NX_POOL], canonical[NX_POOL], actual[TRIAL_ID_BYTES];
    for (unsigned i = 0; i < NX_POOL; ++i) bytes[i] = mapped[i];
    (void)nx_emit(canonical, kind, !!kind && fault == 2);
    tw_hash(bytes, NX_POOL, actual);
    return tw_bytes_equal(bytes, canonical, NX_POOL) &&
        (!kind || tw_bytes_equal(actual, wanted, sizeof(actual)));
}

/* Native calls occur only from the installed image. All three pointers
 * refer to fixed private arrays with controlled starts and 64-byte spans. */
static bool native_vectors(void) {
    uint8_t a[72], b[72], output[72], before_a[72], before_b[72], expected[64];
    for (unsigned case_id = 0; case_id < 9; ++case_id) {
        unsigned off = 1u + case_id/3u;
        for (unsigned i = 0; i < sizeof(a); ++i) {
            a[i] = (uint8_t)(i*17u + case_id*29u);
            b[i] = (uint8_t)((i*i + 63u) ^ (i>>1) ^ (case_id*3u));
            output[i] = 0xa5;
        }
        copy(before_a, a, sizeof(a));
        copy(before_b, b, sizeof(b));
        for (unsigned i = 0; i < sizeof(expected); ++i)
            expected[i] = (uint8_t)(a[i+off] ^ b[i+off]);
        /* Separate buffers, dst==left, and dst==right (offset by 1-3). */
        uint8_t *dest = case_id%3u == 0 ? output : case_id%3u == 1 ? a : b;
        eid_native_xor64(dest+off, a+off, b+off);
        if (!tw_bytes_equal(dest+off, expected, sizeof(expected))) return false;
        for (unsigned i = 0; i < sizeof(output); ++i) {
            if (dest != a || i < off || i >= off+64u) if (a[i] != before_a[i]) return false;
            if (dest != b || i < off || i >= off+64u) if (b[i] != before_b[i]) return false;
            if (dest != output || i < off || i >= off+64u) if (output[i] != 0xa5) return false;
        }
    }
    return true;
}
static bool native_proof(unsigned kind, bool available) {
    if (kind == NX_AVX2 && !available) return false;
    bool ok;
    if (kind == NX_AVX2) {
        cpu_vector_state s;
        const char *reason;
        const bool enabled = cpu_vector_begin(&s, true, &reason);
        ok = enabled && native_vectors();
        ok = cpu_vector_end(&s) && ok;
    } else ok = native_vectors();
    serial_write(ok ? "EIDOLON_NATIVE_PROOF accepted kind=" : "EIDOLON_NATIVE_PROOF rejected kind=");
    serial_write(kind == NX_AVX2 ? "avx2" : "scalar");
    if (ok) serial_write(" cases=9 bytes-per-call=64");
    serial_write("\n");
    return ok;
}
static void native_key(unsigned kind, uint8_t key[TRIAL_ID_BYTES]) {
    const uint8_t recipe[12] = { 'X','O','R','6','4',1,64,(uint8_t)kind,0,0,0,0 };
    tw_hash(recipe, sizeof(recipe), key);
}
