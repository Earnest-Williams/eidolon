#include "txn.h"
#include "serial.h"
#include "handoff.h"

enum { SIZE = 512, BODY = 508, MODE_SECTOR = 1, DATA = 16, ROOT = 24 };
static const uint8_t magic[] = {'E','I','D','M','4','R','0','1'};
static uint32_t get32(const uint8_t *buf) {
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= (uint32_t)buf[i] << (i * 8);
    return v;
}
static void set32(uint8_t *buf, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) buf[i] = (uint8_t)(v >> (i * 8));
}
static uint32_t crc32c(const uint8_t *buf, unsigned len) {
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < len; ++i) {
        crc ^= buf[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (UINT32_C(0x82f63b78) & (0u - (crc & 1u)));
    }
    return ~crc;
}
static int io(const txn_fixture *d, uint32_t op, uint64_t sector) {
    return d->io(d->device, op, sector);
}
static void stage(unsigned generation, const char *name) {
    serial_write("EIDOLON_TXN_STAGE generation=");
    serial_hex_width(generation, 8);
    serial_write(" stage=");
    serial_write(name);
    serial_write("\n");
}
static void report(unsigned gen, uint32_t data_crc) {
    serial_write("EIDOLON_TXN_RECOVERED generation=");
    serial_hex_width(gen, 8);
    serial_write(" payload-crc=");
    serial_hex_width(data_crc, 8);
    serial_write("\n");
}
/* Return IO failure separately from an invalid, unreadable-as-a-record slot.
 * In particular a transient read failure must not allow a writer to
 * treat a live generation as free space. */
static int scan(const txn_fixture *d, unsigned *latest, uint32_t *digest, unsigned *nonempty) {
    uint8_t *p = d->sector;
    *latest = 0;
    *nonempty = 0;
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (!io(d, TXN_IN, ROOT + slot)) return 0;
        for (unsigned i = 0; i < SIZE; ++i)
            if (p[i]) { *nonempty = 1; break; }
        unsigned valid = 1;
        for (unsigned i = 0; i < sizeof(magic); ++i)
            if (p[i] != magic[i]) valid = 0;
        const uint32_t gen = get32(p + 8), payload = get32(p + 16);
        if (!valid || !gen || ((gen - 1u) & 1u) != slot ||
            get32(p + 12) != DATA + slot ||
            get32(p + BODY) != crc32c(p, BODY)) continue;
        if (!io(d, TXN_IN, DATA + slot)) return 0;
        if (get32(p) == gen && crc32c(p, SIZE) == payload && gen > *latest) {
            *latest = gen;
            *digest = payload;
        }
    }
    return 1;
}
const char *txn_run(const txn_fixture *d, unsigned recover_only) {
    unsigned latest, nonempty;
    uint32_t digest = 0;
    if (!scan(d, &latest, &digest, &nonempty)) return "recovery-read";
    if (!latest && nonempty) return "txn-no-valid-generation";
    if (recover_only) {
        report(latest, digest);
        return 0;
    }
    if (d->readonly) return "txn-readonly";
    uint8_t *p = d->sector;
    if (!io(d, TXN_IN, MODE_SECTOR)) return "fixture-mode-read";
    const uint8_t cut = p[0];
    if (cut > 3) return "fixture-mode";
    for (unsigned i = 1; i < SIZE; ++i)
        if (p[i]) return "fixture-mode";
    if (latest == UINT32_MAX) return "generation-overflow";
    const unsigned next = latest + 1u, slot = latest & 1u;
    for (unsigned i = 0; i < SIZE; ++i) p[i] = (uint8_t)(next * 37u + i * 19u);
    set32(p, next);
    const uint32_t payload = crc32c(p, SIZE);
    if (!io(d, TXN_OUT, DATA + slot)) return "txn-data-write";
    if (cut == 1) { stage(next, "data-written"); eidolon_park(); }
    if (!io(d, TXN_FLUSH, 0)) return "txn-data-flush";
    if (cut == 2) { stage(next, "data-flushed"); eidolon_park(); }
    for (unsigned i = 0; i < SIZE; ++i) p[i] = 0;
    for (unsigned i = 0; i < sizeof(magic); ++i) p[i] = magic[i];
    set32(p + 8, next);
    set32(p + 12, DATA + slot);
    set32(p + 16, payload);
    set32(p + BODY, crc32c(p, BODY));
    if (!io(d, TXN_OUT, ROOT + slot)) return "txn-root-write";
    if (cut == 3) { stage(next, "root-written"); eidolon_park(); }
    if (!io(d, TXN_FLUSH, 0)) return "txn-root-flush";
    stage(next, "acknowledged");
    return 0;
}
