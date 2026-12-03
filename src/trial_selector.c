#ifdef EIDOLON_OBJECT_BOOT
#include "object_store.h"
#endif
#include "efi.h"
#include "trial_wire.h"
#include "serial.h"
#include "watchdog.h"
#ifdef EIDOLON_RECIPE_BOOT
#include "recovery_image.h"
static efi_boot_services *rescue_bs;
static efi_handle rescue_parent;
#endif
#ifdef EIDOLON_CATALOG_SELECTOR
#include "cpu.h"
#include "catalog_pins.h"
#endif

_Alignas(4096) static uint8_t sector[TW_SECTOR];
_Alignas(4096) static uint8_t image_bytes[TW_IMAGE_SECTORS * TW_SECTOR];
static struct trial_options options;
static struct trial_selection records[2];
static unsigned sizes[2];
static const efi_guid block_guid = EFI_BLOCK_IO_GUID;
static const efi_guid image_guid = EFI_LOADED_IMAGE_GUID;
struct journal { efi_block_io *io; uint64_t seq; };

static int read_blocks(efi_block_io *b, uint64_t lba, void *data, unsigned size) {
    return b->read_blocks(b, b->media->media_id, lba, size, data) == EFI_SUCCESS;
}
static efi_block_io *find_disk(efi_boot_services *bs) {
    efi_handle *handles = 0;
    size_t count = 0;
    efi_block_io *found = 0;
    if (bs->locate_handle_buffer(EFI_BY_PROTOCOL, &block_guid, 0, &count, &handles) != EFI_SUCCESS)
        return 0;
    for (size_t i = 0; i < count; ++i) {
        void *protocol = 0;
        if (bs->handle_protocol(handles[i], &block_guid, &protocol) != EFI_SUCCESS || !protocol)
            continue;
        efi_block_io *b = protocol;
        if (!b->media || !b->media->present || b->media->partition || b->media->removable ||
            b->media->block_size != TW_SECTOR || b->media->last_block != TW_SECTORS-1 ||
            (b->media->io_align > 1 && 4096 % b->media->io_align != 0) ||
            !read_blocks(b, 0, sector, TW_SECTOR) || !tw_tagged(sector)) continue;
        if (found) { found = 0; break; }
        found = b;
    }
    (void)bs->free_pool(handles);
    return found;
}
static int commit(void *opaque, const struct trial_selection *r) {
    struct journal *j = opaque;
    efi_block_io *b = j->io;
    /* Every refusal is reported: the caller falls back to the confirmed
       pair, which would otherwise look like an ordinary confirmed boot. */
    if (b->media->readonly) {
        serial_write("EIDOLON_TRIAL_COMMIT_FAILED reason=readonly\n");
        return 0;
    }
    if (j->seq == UINT64_MAX) {
        serial_write("EIDOLON_TRIAL_COMMIT_FAILED reason=sequence\n");
        return 0;
    }
    const uint64_t next = j->seq + 1;
    tw_store_record(sector, next, r);
    if (b->write_blocks(b, b->media->media_id, TW_JOURNAL + (next & 1u), TW_SECTOR, sector) != EFI_SUCCESS ||
        b->flush_blocks(b) != EFI_SUCCESS) {
        serial_write("EIDOLON_TRIAL_COMMIT_FAILED reason=io\n");
        return 0;
    }
    j->seq = next;
    return 1;
}
static int blank(const uint8_t *p) {
    for (unsigned i = 0; i < TW_SECTOR; ++i) if (p[i]) return 0;
    return 1;
}
#ifdef EIDOLON_OBJECT_BOOT
static int object_read(void *ctx,uint64_t lba,uint8_t *out) {
    if (!read_blocks(ctx,lba,sector,TW_SECTOR)) return 0;
    for (unsigned i=0;i<TW_SECTOR;++i) out[i]=sector[i];
    return 1;
}
#endif
#ifdef EIDOLON_BOOTFS
#include "bootfs_efi.inc"
#endif
static int find_pair(efi_block_io *b, const struct trial_pair *p) {
    uint8_t digest[TRIAL_ID_BYTES];
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (!read_blocks(b, TW_STATE + slot, sector, TW_SECTOR) || tw_read64(sector) != p->generation)
            continue;
        tw_hash(sector, TW_SECTOR, digest);
        if (!tw_bytes_equal(digest, p->state, sizeof(digest))) continue;
#ifdef EIDOLON_BOOTFS
        struct bootfs_binding bind;
        if(!bootfs_decode(sector,&bind) || !bind_fs(&bind)) {
            serial_write("EIDOLON_BOOTFS_REFUSE storage-binding\n");
            continue;
        }
#endif
#ifdef EIDOLON_OBJECT_BOOT
        struct es_manifest m;
        const struct es_disk disk={b,object_read,0};
        if (!es_decode(sector+ES_OFFSET,&m) ||
            !es_verify(&disk,ES_SLOT+slot*ES_MAX*ES_EXTENT,&m)) continue;
#endif
        const unsigned len = sizes[slot];
        const unsigned rounded = (len + TW_SECTOR-1u) & ~(TW_SECTOR-1u);
        if (!read_blocks(b, TW_IMAGE + slot*TW_IMAGE_SECTORS, image_bytes, rounded)) continue;
        tw_hash(image_bytes, len, digest);
        if (tw_bytes_equal(digest, p->build, sizeof(digest))) return (int)slot;
    }
    return -1;
}
#ifdef EIDOLON_CATALOG_SELECTOR
static int catalog_pair_equal(const struct trial_pair *given, const struct trial_pair *pinned) {
    return given->generation == pinned->generation &&
           tw_bytes_equal(given->build, pinned->build, TRIAL_ID_BYTES) &&
           tw_bytes_equal(given->state, pinned->state, TRIAL_ID_BYTES);
}
static const char *catalog_refusal(const struct trial_pair *pair, int slot) {
    if (slot < 0 || slot > 1 || !catalog_pair_equal(pair, &catalog_pins[slot])) return "binding";
    if (slot == 1 && !cpu_has_avx2_state_support()) return "avx2";
    return 0;
}
static void catalog_refuse(const char *role, const char *reason) {
    serial_write("EIDOLON_CATALOG_REFUSE role=");
    serial_write(role);
    serial_write(" reason=");
    serial_write(reason);
    serial_write("\n");
}
#endif

static efi_status fail(const char *why, efi_status status) {
    serial_write("EIDOLON_TRIAL_SELECTOR_FAIL reason=");
    serial_write(why);
    serial_write(" status=");
    serial_hex(status);
    serial_write("\n");
#ifdef EIDOLON_RECIPE_BOOT
    efi_handle rescue = 0;
    if (rescue_bs && rescue_bs->load_image(0, rescue_parent, 0,
            (void *)recovery_image, sizeof(recovery_image), &rescue) == EFI_SUCCESS) {
        serial_write("EIDOLON_RECOVERY_FLOOR read-only\n");
        (void)rescue_bs->start_image(rescue, 0, 0);
    }
#endif
    for (;;) __asm__ volatile("cli; hlt");
}

efi_status efi_main(efi_handle self, efi_system_table *st) {
    serial_init();
    serial_write("\nEIDOLON_TRIAL_SELECTOR_BEGIN\n");
    efi_boot_services *bs = st->boot_services;
#ifdef EIDOLON_BOOTFS
    fs_bs=bs;
#endif
#ifdef EIDOLON_RECIPE_BOOT
    rescue_bs = bs;
    rescue_parent = self;
#endif
    struct journal journal = {find_disk(bs), 0};
    if (!journal.io) return fail("disk", 0);
    if (!read_blocks(journal.io, TW_CONFIG, sector, TW_SECTOR)) return fail("config", 0);
    for (unsigned i = 0; i < 2; ++i) {
        sizes[i] = tw_read32(sector + 8 + 4*i);
        if (!sizes[i] || sizes[i] > sizeof(image_bytes)) return fail("size", 0);
    }

    const unsigned watchdog_mode = sector[TW_WATCHDOG_CONFIG];
    if (watchdog_mode > TW_WATCHDOG_EARLY_HANG) return fail("watchdog-mode", 0);
    unsigned suspect = 0, latest = 0;
    uint64_t observed[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t seq;
        if (!read_blocks(journal.io, TW_JOURNAL + i, sector, TW_SECTOR)) return fail("journal-read", 0);
        if (tw_load_record(sector, i, &seq, &records[i])) {
            observed[i] = seq;
            if (seq > journal.seq) { journal.seq = seq; latest = i; }
        } else if (!blank(sector)) suspect = 1;
    }
    if (!journal.seq) return fail("no-journal", 0);
    const struct trial_selection *r = &records[latest];
    if (observed[latest ^ 1u] != journal.seq - 1u) suspect = 1;
    const struct trial_pair *confirmed = &r->confirmed;
    int confirmed_slot = find_pair(journal.io, confirmed);
    int force_recovery = 0;
#ifdef EIDOLON_CATALOG_SELECTOR
    const char *refusal = catalog_refusal(confirmed, confirmed_slot);
    if (refusal) {
        catalog_refuse("confirmed", refusal);
        confirmed = &catalog_pins[0];
        confirmed_slot = find_pair(journal.io, confirmed);
        if (confirmed_slot != 0) return fail("catalog-baseline-pair", 0);
        force_recovery = 1; /* Recovery is read-only and cannot promote a staged pair. */
    }
#endif
    if (confirmed_slot < 0) return fail("confirmed-pair", 0);

    struct trial_health health;
    const int candidate_slot = r->phase != TRIAL_NONE ? find_pair(journal.io, &r->candidate) : -1;
    int valid_candidate = candidate_slot >= 0;
    int skip_pending = 0;
#ifdef EIDOLON_CATALOG_SELECTOR
    if (!suspect && !force_recovery && r->phase != TRIAL_NONE) {
        const char *candidate_refusal = catalog_refusal(&r->candidate, candidate_slot);
        if (!candidate_refusal && candidate_slot != 1) candidate_refusal = "binding";
        if (candidate_refusal) {
            catalog_refuse("candidate", candidate_refusal);
            valid_candidate = 0;
            skip_pending = r->phase == TRIAL_PENDING; /* No attempt made on this CPU. */
        }
    }
#endif
#ifdef EIDOLON_BOOTFS
    if(!suspect && !valid_candidate && r->phase!=TRIAL_NONE) {
        /* A rejected binding is never authorized to launch. Abandon it
           while retaining the attempt counter, including on a cold retry. */
        if(trial_abandon(r,commit,&journal)) serial_write("EIDOLON_BOOTFS_REJECTED\n");
        skip_pending=1;
    }
#endif
    const int healthy = valid_candidate && read_blocks(journal.io, TW_HEALTH, sector, TW_SECTOR) &&
                        tw_load_health(sector, &health);
    enum trial_result result = TRIAL_CONFIRMED;
    const struct trial_pair *pair = confirmed;
    uint64_t attempt = 0;
    if (!suspect && !force_recovery && !skip_pending) {
        result = trial_boot(r, healthy ? &health : 0, commit, &journal, &options.pair, &attempt);
        if (result == TRIAL_INVALID) return fail("record", 0);
        if (result != TRIAL_LAUNCH || valid_candidate) pair = &options.pair;
        else { attempt = 0; result = TRIAL_CONFIRMED; }
    } else if (suspect) serial_write("EIDOLON_TRIAL_JOURNAL_DEGRADED\n");

    int slot = find_pair(journal.io, pair);
    if (slot < 0 && result == TRIAL_LAUNCH) {
        pair = confirmed;
        attempt = 0;
        result = TRIAL_CONFIRMED;
        slot = find_pair(journal.io, pair);
    }
    if (slot < 0) return fail("selected-pair", 0);
    efi_handle child = 0;
    efi_loaded_image *loaded = 0;
    for (;;) {
#ifdef EIDOLON_CATALOG_SELECTOR
        if (catalog_refusal(pair, slot)) return fail("catalog-selected-pair", 0);
        serial_write("EIDOLON_CATALOG_LOAD slot=");
        serial_hex_width((unsigned)slot, 1);
        serial_write("\n");
#endif
        efi_status status = bs->load_image(0, self, 0, image_bytes, sizes[slot], &child);
        const char *error = "load-image";
        if (status == EFI_SUCCESS) {
            void *protocol = 0;
            status = bs->handle_protocol(child, &image_guid, &protocol);
            if (status == EFI_SUCCESS && protocol) {
                if (result != TRIAL_LAUNCH || !watchdog_mode || watchdog_arm()) {
                    if (result == TRIAL_LAUNCH && watchdog_mode) serial_write("EIDOLON_WATCHDOG_ARMED\n");
                    loaded = protocol;
                    break;
                }
                serial_write("EIDOLON_WATCHDOG_UNAVAILABLE\n");
                error = 0;
            } else error = "loaded-image-protocol";
            (void)bs->unload_image(child);
        }
        if (result != TRIAL_LAUNCH) return fail(error, status);
        if (error) serial_write("EIDOLON_TRIAL_LOAD_REJECTED\n");
        pair = confirmed;
        attempt = 0;
        result = TRIAL_CONFIRMED;
        slot = find_pair(journal.io, pair);
        if (slot < 0) return fail("selected-pair", 0);
    }
    options.magic = TW_OPTIONS_MAGIC;
    options.attempt = attempt;
    options.slot = (unsigned)slot;
    options.watchdog_mode = attempt ? watchdog_mode : 0;
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        options.pair.build[i] = pair->build[i];
        options.pair.state[i] = pair->state[i];
    }
    options.pair.generation = pair->generation;
    loaded->load_options = &options;
    loaded->load_options_size = sizeof(options);
    serial_write(result == TRIAL_LAUNCH ? "EIDOLON_TRIAL_LAUNCH\n" :
                 result == TRIAL_PROMOTED ? "EIDOLON_TRIAL_PROMOTED\n" : "EIDOLON_TRIAL_CONFIRMED\n");
    const efi_status status = bs->start_image(child, 0, 0);
    return fail("child-returned", status);
}
