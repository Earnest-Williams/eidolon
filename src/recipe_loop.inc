/* Included after shared Q35 image composition and proof helpers. */
#include "recipe.h"
enum { OBS_LBA = 48, LEDGER_LBA = 352, LIMIT = 24, OBS_FACT_COUNT = 2 };
static const struct recipe recipes[] = {
#include "boot_recipes.h"
};
static const uint8_t obs_magic[] = "EID23OBS";
static const uint8_t trial_magic[] = "EID23TRY";
static uint8_t outcomes[LIMIT][TRIAL_ID_BYTES];
static unsigned rejected_count;

static void zero(uint8_t *p, unsigned n) {
    volatile uint8_t *q = p;
    for (unsigned i = 0; i < n; ++i) q[i] = 0;
}
static bool blank(const uint8_t *p) {
    for (unsigned i = 0; i < TW_SECTOR; ++i) if (p[i]) return false;
    return true;
}
static void put64(uint8_t *p, uint64_t n) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(n >> (8*i));
}
static void seal(uint8_t *p) {
    tw_hash(p, TW_SECTOR-TRIAL_ID_BYTES, p+TW_SECTOR-TRIAL_ID_BYTES);
}
static bool sealed(const uint8_t *p) {
    uint8_t h[TRIAL_ID_BYTES];
    tw_hash(p, TW_SECTOR-TRIAL_ID_BYTES, h);
    return tw_bytes_equal(h, p+TW_SECTOR-TRIAL_ID_BYTES, sizeof(h));
}
static void store_if_changed(const txn_fixture *d, unsigned lba) {
    seal(expected_state);
    if (tw_bytes_equal(read(d, lba), expected_state, TW_SECTOR)) return;
    copy(d->sector, expected_state, TW_SECTOR);
    write(d, lba);
    flush(d);
    if (!tw_bytes_equal(read(d, lba), expected_state, TW_SECTOR)) halt("record-readback");
}
static bool check_image_state(const txn_fixture *d, unsigned slot, const struct trial_pair *p) {
    const uint8_t *s = read(d, TW_STATE+slot);
    uint8_t h[TRIAL_ID_BYTES];
    tw_hash(s, TW_SECTOR, h);
    return tw_read64(s) == p->generation && tw_bytes_equal(h, p->state, sizeof(h));
}
static void remember_latest(const txn_fixture *d, unsigned slot,
                            const struct trial_selection *now, const struct trial_selection *then) {
    if (then->phase != TRIAL_SPENT || now->attempt != then->attempt) halt("outcome-journal");
    const bool success = same(&now->confirmed, &then->candidate);
    if (!success && !same(&now->confirmed, &then->confirmed)) halt("outcome-parent");
    const unsigned candidate_slot = success ? slot : slot^1u;
    if (!check_image_state(d, candidate_slot, &then->candidate)) halt("outcome-state");
    uint8_t key[TRIAL_ID_BYTES];
    copy(key, d->sector+80, sizeof(key));
    unsigned nonzero = 0;
    for (unsigned i = 0; i < sizeof(key); ++i) nonzero |= key[i];
    if (!nonzero) halt("outcome-key");
    zero(expected_state, TW_SECTOR);
    copy(expected_state, trial_magic, 8);
    put64(expected_state+8, now->attempt);
    expected_state[16] = success ? 1 : 2;
    copy(expected_state+24, key, sizeof(key));
    const unsigned lba = LEDGER_LBA+(unsigned)now->attempt-1;
    uint8_t *old = read(d, lba);
    if (!blank(old)) {
        seal(expected_state);
        if (!tw_bytes_equal(old, expected_state, TW_SECTOR)) halt("ledger-conflict");
    } else {
        store_if_changed(d, lba);
        serial_write(success ? "EIDOLON_RECIPE_OUTCOME accepted key=" : "EIDOLON_RECIPE_OUTCOME rejected key=");
        digest(key);
        serial_write("\n");
    }
}
static void read_ledger(const txn_fixture *d, unsigned count) {
    rejected_count = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t *raw = read(d, LEDGER_LBA+i);
        if (!tw_bytes_equal(raw, trial_magic, 8) || !sealed(raw) ||
            tw_read64(raw+8) != i+1u || (raw[16] != 1 && raw[16] != 2)) halt("ledger-invalid");
        if (raw[16] == 2) copy(outcomes[rejected_count++], raw+24, TRIAL_ID_BYTES);
    }
}
static unsigned aes_probe(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    return (c >> 25) & 1u;
}
static void publish_facts(const txn_fixture *d, const uint8_t facts[], unsigned selected) {
    zero(expected_state, TW_SECTOR);
    copy(expected_state, obs_magic, 8);
    copy(expected_state+8, facts, OBS_FACT_COUNT);
    expected_state[16] = (uint8_t)selected;
    store_if_changed(d, OBS_LBA);
    serial_write("EIDOLON_RECIPE_FACTS avx2=");
    serial_hex_width(facts[FACT_AVX2], 1);
    serial_write(" capsule=");
    serial_hex_width(facts[FACT_CAPSULE], 1);
    serial_write(" irrelevant-aes=");
    serial_hex_width(aes_probe(), 1);
    serial_write("\n");
}
extern uint32_t cpu_avx2_mul16(uint32_t a, uint32_t b);

static bool prove_bound_capsule(unsigned cpu) {
    serial_write(cpu == AVX2 ? "EIDOLON_RECIPE_CAPSULE binding=avx2\n" :
                               "EIDOLON_RECIPE_CAPSULE binding=scalar\n");
    if (cpu != AVX2) return prove_portable(0);
    cpu_vector_state state;
    const char *reason;
    const bool ready = cpu_vector_begin(&state, true, &reason);
    const bool works = ready && prove_portable(cpu_avx2_mul16);
    return cpu_vector_end(&state) && works;
}
void generation_run(const txn_fixture *d, const struct trial_options *o) {
    const unsigned generation = profile[GEN], selected = profile[CPU], portable = profile[PORTABLE];
    if (!o || o->magic != TW_OPTIONS_MAGIC || !generation || o->slot != ((generation-1u)&1u) ||
        o->pair.generation != generation || selected > AVX2 || portable > 1 ||
        (selected == AUTO && (generation != 1 || portable)) ||
        !check_image_state(d, (unsigned)o->slot, &o->pair) ||
        d->sector[8] != selected || d->sector[9] != portable) halt("profile");
#ifdef EIDOLON_NATIVE_XOR
    const unsigned kind = profile[NATIVE];
    if (kind > NX_AVX2 || (kind && (kind != selected || !portable)) ||
        d->sector[10] != kind) halt("native-profile");
    uint8_t native_digest[TRIAL_ID_BYTES];
    copy(native_digest, d->sector+112, sizeof(native_digest));
#endif
    uint8_t *config = read(d, TW_CONFIG);
    const unsigned len = tw_read32(config+8), fault = config[FAULT_GENERATION];
    if (len < PROFILE || len > sizeof(pe) || tw_read32(config+12) != len ||
        config[TW_WATCHDOG_CONFIG] != TW_WATCHDOG_HEALTHY ||
#ifdef EIDOLON_NATIVE_XOR
        fault > 2) halt("fixture-config");
    if (!native_bytes(kind, fault, native_digest)) halt("native-byte-proof");
#else
        fault > 1) halt("fixture-config");
#endif
    log_generation("EIDOLON_GENERATION_RUNNING", generation, selected, portable);
    serial_write(o->attempt ? " trial=1 image=" : " trial=0 image=");
    digest(o->pair.build);
    serial_write("\n");

    const bool advertised = cpu_has_avx2_state_support();
    bool vector = false;
    const bool cpu_ok = cpu_dispatch_probe(o->attempt ? selected != SCALAR : true, &vector);
    /* If a vector proof fails, independently verify the fallback before
     * reporting the vector failure as data rather than silently trusting it. */
    bool scalar_vector = false;
    if (!cpu_ok && (o->attempt || !cpu_dispatch_probe(false, &scalar_vector))) halt("cpu-proof");
    const bool binding_ok = selected != AVX2 || (cpu_ok && vector);
    uint8_t facts[FACT_COUNT] = { advertised ? (cpu_ok && vector ? VERIFIED : FAILED) : ABSENT, UNKNOWN };
    if (selected != AUTO && binding_ok) facts[FACT_CAPSULE] = prove_bound_capsule(selected) ? VERIFIED : FAILED;

#ifdef EIDOLON_NATIVE_XOR
    if (kind && binding_ok && !native_proof(kind, vector)) halt("native-oracle");
#endif
    if (o->attempt) {
        if (fault == 1 && portable && selected == SCALAR) halt("injected-pre-health");
        if (!binding_ok || (portable && facts[FACT_CAPSULE] != VERIFIED)) halt("recipe-proof");
        tw_store_health(d->sector, o->attempt, &o->pair);
        write(d, TW_HEALTH);
        flush(d);
        if (!watchdog_disarm()) halt("watchdog-disarm");
        log_generation("EIDOLON_GENERATION_HEALTH", generation, selected, portable);
        serial_write("\n");
        reboot();
    }

    struct trial_selection r[2];
    uint64_t seq[2] = {0,0};
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *p = read(d, TW_JOURNAL+i);
        if (!tw_load_record(p, i, &seq[i], &r[i]) && !blank(p)) halt("journal-invalid");
    }
    const unsigned j = seq[1] > seq[0] ? 1u : 0u;
    const struct trial_selection *now = &r[j];
    if (!seq[j] || seq[j^1u] != seq[j]-1u || now->phase != TRIAL_NONE ||
        now->attempt > LIMIT || !same(&now->confirmed, &o->pair) ||
        seq[j] != 1u + 3u*now->attempt) halt("journal-no-stage");
    if (now->attempt) remember_latest(d, (unsigned)o->slot, now, &r[j^1u]);
    read_ledger(d, (unsigned)now->attempt);
    publish_facts(d, facts, selected);
    for (unsigned i = 0; i < sizeof(recipes)/sizeof(recipes[0]); ++i) {
        const struct recipe *r = &recipes[i];
        struct recipe_plan result;
        if (!recipe_match(r, facts, selected, portable, &result)) continue;
        const uint8_t *key = result.key;
        unsigned n = 0;
        while (n < rejected_count && !tw_bytes_equal(key, outcomes[n], RECIPE_KEY_BYTES)) ++n;
        if (n != rejected_count) {
            serial_write("EIDOLON_RECIPE_SKIP rejected ");
            serial_write(r->id);
            serial_write(" key=");
            digest(key);
            serial_write("\n");
            continue;
        }
        if (generation == 255 || now->attempt == LIMIT) halt("budget");
        serial_write("EIDOLON_RECIPE_CHOOSE ");
        serial_write(r->id);
        serial_write(" key=");
        digest(key);
        serial_write("\n");
        compose_successor(d, o, len, generation, result.cpu, result.portable, now, seq[j], key, 0, 0);
    }
#ifdef EIDOLON_NATIVE_XOR
    if (!kind && portable && binding_ok && facts[FACT_CAPSULE] == VERIFIED) {
        uint8_t key[TRIAL_ID_BYTES];
        native_key(selected, key);
        unsigned n = 0;
        while (n < rejected_count && !tw_bytes_equal(key, outcomes[n], sizeof(key))) ++n;
        if (n < rejected_count) {
            serial_write("EIDOLON_NATIVE_SKIP rejected key=");
            digest(key);
            serial_write("\n");
        } else {
            if (generation == 255 || now->attempt == LIMIT) halt("budget");
            compose_successor(d, o, len, generation, selected, portable, now, seq[j],
                              key, selected, fault);
        }
    }
#endif
    log_generation("EIDOLON_RECIPE_IDLE", generation, selected, portable);
    serial_write("\n");
}
