#include "trial_wire.h"

enum { END = TW_SECTOR - 4, PAIR_BYTES = 72 };
static const uint8_t journal_magic[] = "EIDM5J01";
static const uint8_t health_magic[] = "EIDM5H01";

static void write64(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8u*i));
}
uint64_t tw_read64(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8u*i);
    return v;
}
uint32_t tw_read32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
int tw_bytes_equal(const uint8_t *a, const uint8_t *b, unsigned n) {
    for (unsigned i = 0; i < n; ++i) if (a[i] != b[i]) return 0;
    return 1;
}
static void clear(uint8_t *p, unsigned n) {
    /* Volatile only to guarantee no implicit memset in a freestanding image. */
    volatile uint8_t *q = p;
    for (unsigned i = 0; i < n; ++i) q[i] = 0;
}
int tw_tagged(const uint8_t *p) {
    static const uint8_t tag[TW_SECTOR] = TW_TAG;
    return tw_bytes_equal(p, tag, TW_SECTOR);
}
static uint32_t crc32c(const uint8_t *p) {
    uint32_t c = UINT32_MAX;
    for (unsigned i = 0; i < END; ++i) {
        c ^= p[i];
        for (unsigned j = 0; j < 8; ++j)
            c = (c >> 1) ^ (UINT32_C(0x82f63b78) & (0u - (c & 1u)));
    }
    return ~c;
}
static int valid(const uint8_t *p, const uint8_t *magic, unsigned used) {
    if (!tw_bytes_equal(p, magic, 8) || tw_read32(p + END) != crc32c(p)) return 0;
    for (unsigned i = used; i < END; ++i) if (p[i]) return 0;
    return 1;
}
static void put_pair(uint8_t *p, const struct trial_pair *pair) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        p[i] = pair->build[i];
        p[i+40] = pair->state[i];
    }
    write64(p + 32, pair->generation, 8);
}
static void get_pair(const uint8_t *p, struct trial_pair *pair) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        pair->build[i] = p[i];
        pair->state[i] = p[i+40];
    }
    pair->generation = tw_read64(p + 32);
}
int tw_load_record(const uint8_t *p, unsigned slot, uint64_t *seq, struct trial_selection *r) {
    if (!valid(p, journal_magic, 32 + 2 * PAIR_BYTES)) return 0;
    const uint64_t s = tw_read64(p + 8);
    const uint64_t phase = tw_read64(p + 24);
    if (!s || (s & 1u) != slot || phase > TRIAL_SPENT) return 0;
    r->attempt = tw_read64(p + 16);
    r->phase = (enum trial_phase)phase;
    get_pair(p + 32, &r->confirmed);
    get_pair(p + 32 + PAIR_BYTES, &r->candidate);
    *seq = s;
    return 1;
}
void tw_store_record(uint8_t *p, uint64_t seq, const struct trial_selection *r) {
    clear(p, TW_SECTOR);
    for (unsigned i = 0; i < 8; ++i) p[i] = journal_magic[i];
    write64(p + 8, seq, 8);
    write64(p + 16, r->attempt, 8);
    write64(p + 24, (unsigned)r->phase, 8);
    put_pair(p + 32, &r->confirmed);
    put_pair(p + 32 + PAIR_BYTES, &r->candidate);
    write64(p + END, crc32c(p), 4);
}
int tw_load_health(const uint8_t *p, struct trial_health *h) {
    if (!valid(p, health_magic, 16 + PAIR_BYTES)) return 0;
    h->attempt = tw_read64(p + 8);
    get_pair(p + 16, &h->booted);
    return h->attempt != 0;
}
void tw_store_health(uint8_t *p, uint64_t attempt, const struct trial_pair *pair) {
    clear(p, TW_SECTOR);
    for (unsigned i = 0; i < 8; ++i) p[i] = health_magic[i];
    write64(p + 8, attempt, 8);
    put_pair(p + 16, pair);
    write64(p + END, crc32c(p), 4);
}
