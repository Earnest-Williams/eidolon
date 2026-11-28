#include "trial_wire.h"
#include "serial.h"
#include "handoff.h"
#include "watchdog.h"

static _Noreturn void fail(const char *why) {
    serial_write("EIDOLON_TRIAL_KERNEL_FAIL reason=");
    serial_write(why);
    serial_write("\n");
    eidolon_park();
}
static void serial_digest(const uint8_t *p) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) serial_hex_width(p[i], 2);
}
void tw_kernel(const txn_fixture *d, unsigned slot, const struct trial_options *o) {
    uint8_t digest[TRIAL_ID_BYTES];
    if (!o || o->magic != TW_OPTIONS_MAGIC || slot > 1 || o->slot != slot) fail("options");
    if (!d->io(d->device, TXN_IN, TW_STATE + slot)) fail("state-read");
    const uint64_t generation = tw_read64(d->sector);
    tw_hash(d->sector, TW_SECTOR, digest);
    if (o->pair.generation != generation || !tw_bytes_equal(o->pair.state, digest, sizeof(digest)))
        fail("state-identity");
    serial_write("EIDOLON_TRIAL_RUNNING build=");
    serial_hex_width(slot + 1, 2);
    serial_write(" image-sha256=");
    serial_digest(o->pair.build);
    serial_write(" generation=");
    serial_hex(generation);
    serial_write(" state-sha256=");
    serial_digest(digest);
    serial_write(" attempt=");
    serial_hex(o->attempt);
    serial_write("\n");
    if (o->attempt) {
        if (!d->io(d->device, TXN_IN, TW_CONFIG)) fail("config-read");
        if (d->sector[0]) {
            serial_write("EIDOLON_TRIAL_BEFORE_HEALTH\n");
            eidolon_park();
        }
        tw_store_health(d->sector, o->attempt, &o->pair);
        if (d->readonly || !d->io(d->device, TXN_OUT, TW_HEALTH) ||
            !d->io(d->device, TXN_FLUSH, 0)) fail("health-commit");
        serial_write("EIDOLON_TRIAL_HEALTH_DURABLE\n");
        if (o->watchdog_mode) {
            if (!watchdog_disarm()) fail("watchdog-disarm");
            serial_write("EIDOLON_WATCHDOG_DISARMED\n");
        }
    }
    serial_write("EIDOLON_TRIAL_DONE\n");
}
