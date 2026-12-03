#include "trial_wire.h"
#include "cpu.h"
#include "handoff.h"
#include "serial.h"
#include "watchdog.h"
#include "x86_io.h"
#include "../portable/vm.h"
#ifdef EIDOLON_OBJECT_BOOT
#include "object_store.h"
#endif

/* The recipe changes only these three profile bytes in its own verified PE.
 * Volatile forces runtime reads of the actual profile that firmware loaded. */
enum { PREFIX = 16, GEN = 16, CPU = 17, PORTABLE = 18,
#ifdef EIDOLON_NATIVE_XOR
       NATIVE = 19, PROFILE = 20,
#else
       PROFILE = 19,
#endif
       SEED = 1, CPU_LEARNED = 2, PORTABLE_LEARNED = 3,
       AUTO = 0, SCALAR = 1, AVX2 = 2, FAULT_GENERATION = 17 };
static const volatile uint8_t profile[PROFILE] = {
    0xa5,0x3a,0xd9,0xc1,0xe8,0x19,0x43,0x2d,0x9c,0x0b,0x46,0xcf,0x23,0x57,0x88,0xf6,
    SEED,AUTO,0
};
static uint8_t pe[TW_IMAGE_SECTORS * TW_SECTOR];
static uint8_t expected_state[TW_SECTOR];
static unsigned output_index;

static _Noreturn void halt(const char *why) {
    serial_write("EIDOLON_GENERATION_STOP reason=");
    serial_write(why);
    serial_write("\n");
    eidolon_park();
}
static _Noreturn void reboot(void) {
    /* Q35 reset control. The fixture label and topology gate all entry here. */
    serial_write("EIDOLON_GENERATION_HANDOFF reboot\n");
    x86_out8(0xcf9, 0x06);
    halt("reset-failed");
}
static void copy(uint8_t *out, const uint8_t *in, unsigned n) {
    for (unsigned i = 0; i < n; ++i) out[i] = in[i];
}
static uint8_t *read(const txn_fixture *d, unsigned lba) {
    if (!d->io(d->device, TXN_IN, lba)) halt("read");
    return d->sector;
}
static void write(const txn_fixture *d, unsigned lba) {
    if (d->readonly || !d->io(d->device, TXN_OUT, lba)) halt("write");
}
static void flush(const txn_fixture *d) {
    if (!d->io(d->device, TXN_FLUSH, 0)) halt("flush");
}
static bool same(const struct trial_pair *a, const struct trial_pair *b) {
    return a->generation == b->generation &&
           tw_bytes_equal(a->build, b->build, TRIAL_ID_BYTES) &&
           tw_bytes_equal(a->state, b->state, TRIAL_ID_BYTES);
}
static void digest(const uint8_t *p) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) serial_hex_width(p[i], 2);
}
static void log_generation(const char *event, unsigned generation, unsigned cpu, unsigned p) {
    serial_write(event);
    serial_write(" gen=");
    #ifdef EIDOLON_RECIPE_BOOT
    serial_hex_width(generation, 2);
#else
    serial_hex_width(generation, 1);
#endif
    serial_write(" cpu=");
    serial_write(cpu == AVX2 ? "avx2" : cpu == SCALAR ? "scalar" : "auto");
    serial_write(" portable=");
    serial_hex_width(p, 1);
}
static int echo(unsigned char c) {
    static const unsigned char oracle[] = "02ca\n";
    if (output_index >= sizeof(oracle)-1 || c != oracle[output_index]) return 0;
    ++output_index;
    return serial_put_checked(c);
}
static bool prove_portable(uint32_t (*multiply)(uint32_t, uint32_t)) {
    const struct eid_port host = { EID_PORT_CONSOLE, echo, multiply };
    output_index = 0;
    return eid_port_run_demo(&host) == EID_PORT_OK && output_index == 5;
}
static unsigned locate_profile(unsigned len) {
    if (len < PROFILE) halt("no-profile");
    unsigned found = len;
    for (unsigned i = 0; i <= len - PROFILE; ++i) {
        unsigned j = 0;
        while (j < PREFIX && pe[i+j] == profile[j]) ++j;
        if (j != PREFIX) continue;
        if (found != len) halt("duplicate-profile");
        found = i;
    }
    if (found == len) halt("no-profile");
    for (unsigned j = PREFIX; j < PROFILE; ++j)
        if (pe[found+j] != profile[j]) halt("image-profile");
    return found;
}
#ifdef EIDOLON_NATIVE_XOR
#include "native_image.inc"
#endif
#ifdef EIDOLON_OBJECT_BOOT
struct object_target { const txn_fixture *fixture; unsigned first; };
static int object_read(void *v,uint64_t lba,uint8_t *out) {
    struct object_target *t=v;
    if (!t->fixture->io(t->fixture->device,TXN_IN,lba)) return 0;
    copy(out,t->fixture->sector,TW_SECTOR);
    return 1;
}
static int object_write(void *v,uint64_t lba,const uint8_t *in) {
    struct object_target *t=v;
    if (t->fixture->readonly || lba>=ES_MAX*ES_EXTENT) return 0;
    copy(t->fixture->sector,in,TW_SECTOR);
    return t->fixture->io(t->fixture->device,TXN_OUT,t->first+lba);
}
static void show_objects(const txn_fixture *d,unsigned slot) {
    struct es_manifest m;
    if (!es_decode(read(d,TW_STATE+slot)+ES_OFFSET,&m)) halt("object-manifest");
    struct object_target t={d,ES_SLOT+slot*ES_MAX*ES_EXTENT};
    const struct es_disk disk={&t,object_read,object_write};
    if (!es_verify(&disk,t.first,&m)) halt("object-digest");
    for (unsigned i=0;i<m.count;++i) {
        serial_write("EIDOLON_OBJECT name="); serial_write(m.entry[i].name);
        serial_write(" bytes="); serial_hex_width(m.entry[i].size,4);
        serial_write(" sha256="); digest(m.entry[i].hash); serial_write("\n");
    }
    const uint8_t *capsule;
    unsigned size;
    const struct eid_port host={EID_PORT_CONSOLE,serial_put_checked,0};
    if (!es_open(&disk,t.first,&m,"apps/hello.eidb",&capsule,&size) ||
        eid_port_execute(capsule,size,&host)!=EID_PORT_OK) halt("object-execute");
    serial_write("EIDOLON_OBJECT_EXEC apps/hello.eidb\n");
}
static int already_attempted(const txn_fixture *d) {
    const uint8_t *s=read(d,ES_ATTEMPT);
    for (unsigned i=0;i<TW_SECTOR;++i) if (s[i]) return 1;
    return 0;
}
static unsigned cut_mode;
#endif
static void compose_successor(const txn_fixture *d, const struct trial_options *o,
                              unsigned len, unsigned generation, unsigned cpu, unsigned portable,
                              const struct trial_selection *current, uint64_t current_seq,
                              const uint8_t *key, unsigned kind, unsigned fault) {
    const unsigned span = (len + TW_SECTOR - 1)/TW_SECTOR;
    const unsigned source = TW_IMAGE + (unsigned)o->slot*TW_IMAGE_SECTORS;
    const unsigned target = TW_IMAGE + ((unsigned)o->slot^1u)*TW_IMAGE_SECTORS;
    for (unsigned i = 0; i < span; ++i) copy(pe+i*TW_SECTOR, read(d, source+i), TW_SECTOR);
    uint8_t actual[TRIAL_ID_BYTES];
    tw_hash(pe, len, actual);
    if (!tw_bytes_equal(actual, o->pair.build, sizeof(actual))) halt("source-image");
    const unsigned off = locate_profile(len);
    pe[off+GEN] = (uint8_t)(generation+1u);
    pe[off+CPU] = (uint8_t)cpu;
    pe[off+PORTABLE] = (uint8_t)portable;

#ifdef EIDOLON_NATIVE_XOR
    uint8_t code_hash[TRIAL_ID_BYTES];
    pe[off+NATIVE] = (uint8_t)kind;
    native_lower(len, kind, fault, code_hash);
#else
    (void)kind;
    (void)fault;
#endif

    struct trial_pair candidate;
    candidate.generation = generation+1u;
    tw_hash(pe, len, candidate.build);
    for (unsigned i = 0; i < TW_SECTOR; ++i) expected_state[i] = 0;
    expected_state[0] = (uint8_t)candidate.generation;
    expected_state[8] = (uint8_t)cpu;
    expected_state[9] = (uint8_t)portable;
    copy(expected_state+16, o->pair.build, TRIAL_ID_BYTES);
    copy(expected_state+48, o->pair.state, TRIAL_ID_BYTES);
    if (key) copy(expected_state+80, key, TRIAL_ID_BYTES);
#ifdef EIDOLON_NATIVE_XOR
    expected_state[10] = (uint8_t)kind;
    copy(expected_state+112, code_hash, sizeof(code_hash));
#endif
#ifdef EIDOLON_OBJECT_BOOT
    struct es_manifest manifest;
    struct object_target t={d,ES_SLOT+((unsigned)o->slot^1u)*ES_MAX*ES_EXTENT};
    const struct es_disk disk={&t,object_read,object_write};
    copy(expected_state+ES_OFFSET,read(d,ES_IMPORT_META),ES_MANIFEST);
    if (!es_decode(expected_state+ES_OFFSET,&manifest) || !es_verify(&disk,ES_IMPORT,&manifest))
        halt("object-import");
    /* Acknowledge the request before touching inactive extents. Never
       automatically repeat an interrupted attempt on a later cold boot. */
    for (unsigned i=0;i<TW_SECTOR;++i) d->sector[i]=0;
    d->sector[0]=1;
    write(d,ES_ATTEMPT); flush(d);
    if (!es_copy(&disk,&manifest)) halt("object-copy");
#endif
    tw_hash(expected_state, TW_SECTOR, candidate.state);
    struct trial_selection next;
    if (!trial_stage(current, &candidate, &next)) halt("staging-policy");

    for (unsigned i = 0; i < span; ++i) {
        copy(d->sector, pe+i*TW_SECTOR, TW_SECTOR);
        write(d, target+i);
    }
    const unsigned state_lba = TW_STATE + ((unsigned)o->slot^1u);
    copy(d->sector, expected_state, TW_SECTOR);
    write(d, state_lba);
    flush(d);
    for (unsigned i = 0; i < span; ++i)
        if (!tw_bytes_equal(read(d, target+i), pe+i*TW_SECTOR, TW_SECTOR)) halt("image-readback");
    if (!tw_bytes_equal(read(d, state_lba), expected_state, TW_SECTOR)) halt("state-readback");

#ifdef EIDOLON_OBJECT_BOOT
    if (!es_verify(&disk,t.first,&manifest)) halt("object-readback");
    if (cut_mode==1) halt("cut-after-payload-flush");
#endif
    const uint64_t sequence = current_seq+1;
    tw_store_record(d->sector, sequence, &next);
#ifdef EIDOLON_OBJECT_BOOT
    if (cut_mode==2) {
        /* Model an interrupted sector publication without needing a host
           disk rewrite while the guest is running. Leave checksum invalid. */
        d->sector[TW_SECTOR-1]^=0xa5u;
        write(d,TW_JOURNAL+(sequence&1u)); flush(d);
        halt("cut-torn-publication");
    }
#endif
    write(d, TW_JOURNAL + (sequence & 1u));
    flush(d);
    log_generation("EIDOLON_GENERATION_STAGED", generation+1, cpu, portable);
    serial_write(" image=");
    digest(candidate.build);
    serial_write("\n");
    reboot();
}

#ifndef EIDOLON_RECIPE_BOOT
static void stage(const txn_fixture *d, const struct trial_options *o,
                  unsigned len, unsigned generation, unsigned cpu, unsigned portable) {
    struct trial_selection r[2];
    uint64_t seq[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *raw = read(d, TW_JOURNAL+i);
        if (!tw_load_record(raw, i, &seq[i], &r[i])) {
            for (unsigned j = 0; j < TW_SECTOR; ++j) if (raw[j]) halt("journal-invalid");
        }
    }
    const unsigned slot = seq[1] > seq[0] ? 1 : 0;
    /* Three writes per successful step: pending, spent, promotion. Do not
     * automatically restage from recovery, even if the recovered image is fine. */
    if (seq[slot] != 1u + 3u*(generation-1u) || seq[slot^1] != seq[slot]-1u ||
        r[slot].phase != TRIAL_NONE || r[slot].attempt != generation-1u ||
        !same(&r[slot].confirmed, &o->pair)) halt("recovery-no-restage");

    compose_successor(d, o, len, generation, cpu, portable, &r[slot], seq[slot], 0, 0, 0);
}

void generation_run(const txn_fixture *d, const struct trial_options *o) {
    const unsigned generation = profile[GEN], selected = profile[CPU], portable = profile[PORTABLE];
    if (!o || o->magic != TW_OPTIONS_MAGIC || generation < SEED || generation > PORTABLE_LEARNED ||
        o->slot != ((generation-1u)&1u) || o->pair.generation != generation ||
        (o->attempt && o->attempt != generation-1u) ||
        (generation == SEED ? selected != AUTO : selected != SCALAR && selected != AVX2) ||
        portable != (generation == PORTABLE_LEARNED)) halt("profile");
    uint8_t *state = read(d, TW_STATE+(unsigned)o->slot);
    uint8_t actual[TRIAL_ID_BYTES];
    tw_hash(state, TW_SECTOR, actual);
    if (!tw_bytes_equal(actual, o->pair.state, sizeof(actual)) || tw_read64(state) != generation ||
        state[8] != selected || state[9] != portable) halt("state");
    uint8_t *config = read(d, TW_CONFIG);
    const unsigned len = tw_read32(config+8), fault = config[FAULT_GENERATION];
    if (len < PROFILE || len > sizeof(pe) || tw_read32(config+12) != len ||
        config[TW_WATCHDOG_CONFIG] != TW_WATCHDOG_HEALTHY ||
        (fault && fault != CPU_LEARNED && fault != PORTABLE_LEARNED))
        halt("fixture-config");
    log_generation("EIDOLON_GENERATION_RUNNING", generation, selected, portable);
    serial_write(o->attempt ? " trial=1 image=" : " trial=0 image=");
    digest(o->pair.build);
    serial_write("\n");
#ifdef EIDOLON_OBJECT_BOOT
    cut_mode=config[18];
    if (cut_mode>2) halt("invalid-cut-mode");
    show_objects(d,(unsigned)o->slot);
#endif
    if (o->attempt && fault == generation) halt("injected-pre-health");
    bool vector;
    if (!cpu_dispatch_probe(selected != SCALAR, &vector) ||
        (selected == AVX2 && !vector)) halt("cpu-proof");
    const unsigned learned = vector ? AVX2 : SCALAR;
    if ((portable || (generation == CPU_LEARNED && !o->attempt)) && !prove_portable(0))
        halt("portable-proof");
    if (o->attempt) {
        tw_store_health(d->sector, o->attempt, &o->pair);
        write(d, TW_HEALTH);
        flush(d);
        if (!watchdog_disarm()) halt("watchdog-disarm");
        log_generation("EIDOLON_GENERATION_HEALTH", generation, selected, portable);
        serial_write("\n");
        reboot();
    }
#ifdef EIDOLON_OBJECT_BOOT
    if (generation==CPU_LEARNED || already_attempted(d)) {
        log_generation("EIDOLON_OBJECT_STABLE",generation,selected,portable);
        serial_write("\n"); return;
    }
#endif
    if (generation == PORTABLE_LEARNED) {
        log_generation("EIDOLON_GENERATION_STABLE", generation, selected, portable);
        serial_write("\n");
        return;
    }
    stage(d, o, len, generation, learned, generation == CPU_LEARNED);
}

#else
#include "recipe_loop.inc"
#endif
