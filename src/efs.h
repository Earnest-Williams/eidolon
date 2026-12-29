#ifndef EIDOLON_EFS_H
#define EIDOLON_EFS_H
#include <stddef.h>
#include <stdint.h>

/* EidolonFS v3. A root header points to three copy-on-write trees (name
   bindings by path, objects by locator, extents by object and page), each a
   list of index blocks over leaf blocks. A publication rewrites only the
   leaves and index blocks it changes plus one root header. */
enum { EFS_BLOCK=4096, EFS_PATH=128, EFS_ENTRIES=16384, EFS_EXTENTS=32768,
       EFS_RAM_PAGES=64, EFS_RESERVED_PAGES=2, EFS_DIRTY_PAGES=EFS_RAM_PAGES+EFS_RESERVED_PAGES,
       EFS_FIRST_DATA=3, EFS_TREES=3,
       EFS_BIND_PER_LEAF=28, EFS_OBJECT_PER_LEAF=63, EFS_RUN_PER_LEAF=169,
       EFS_PTR_PER_INDEX=253, EFS_INDEX_MAX=16,
       EFS_BIND_LEAVES=2*((EFS_ENTRIES+EFS_BIND_PER_LEAF-1)/EFS_BIND_PER_LEAF)+2,
       EFS_OBJECT_LEAVES=2*((EFS_ENTRIES+EFS_OBJECT_PER_LEAF-1)/EFS_OBJECT_PER_LEAF)+2,
       EFS_RUN_LEAVES=2*((EFS_EXTENTS+EFS_RUN_PER_LEAF-1)/EFS_RUN_PER_LEAF)+2,
       EFS_LEAF_TOTAL=EFS_BIND_LEAVES+EFS_OBJECT_LEAVES+EFS_RUN_LEAVES };
/* Metadata blocks a commit that changes one file of a small volume writes:
   per tree at most a split leaf pair and its index block. */
enum { EFS_COMMIT_METADATA=EFS_TREES*3 };
/* File data never takes the last free blocks of the data area, so that a
   full volume can still publish the metadata of a deletion after the
   commit that filled it: an eighth of the area, at least two commits'
   worth and at most EFS_META_RESERVE (and never more than half). */
enum { EFS_META_RESERVE=32 };
/* Volumes larger than this many blocks are refused (16 GiB). */
#define EFS_MAX_BLOCKS (UINT64_C(1)<<22)
enum { EFS_PIN_COUNT=4, EFS_PIN_STRIDE=3,
       EFS_PIN_SPAN=EFS_PIN_COUNT*EFS_PIN_STRIDE, EFS_FEATURE_PINS=1, EFS_FEATURE_RECYCLE=2, EFS_FEATURE_NAMESPACE=4,
       EFS_FEATURE_RANDOM_IDS=8, EFS_FEATURE_TIMES=16, EFS_FEATURE_CRASH=32, EFS_FEATURE_LINEAGE=64, EFS_FEATURE_HISTORY=128,
       EFS_CRASH_BLOCKS=16 };
enum { EFS_SLOT_NONE=0, EFS_SLOT_PREV=1, EFS_SLOT_PIN=2, EFS_SLOT_LEASED=2+EFS_PIN_COUNT };
enum { EFS_NS_NONE, EFS_NS_SEQUENTIAL, EFS_NS_RANDOM128 };
typedef struct { uint8_t bytes[16]; } efs_oid;
/* Fill all 16 bytes from a trusted, snapshot-independent entropy source.
 * Return nonzero on success; do not call back into the filesystem. */
typedef int (*efs_entropy)(void *, uint8_t [16]);
/* UTC nanoseconds since 1970, or 0 when the time is unknown. Wall time is a
 * record, never an ordering source: generations remain the order. Do not
 * call back into the filesystem. */
typedef uint64_t (*efs_clock)(void *);
typedef struct { uint8_t uuid[16]; uint64_t gen; uint8_t digest[32]; unsigned managed; } efs_pin;
enum { EFS_HISTORY_CONTROLLER=1, EFS_HISTORY_RESIDENT=2, EFS_HISTORY_UNDO=3,
       EFS_HISTORY_NAME=24 };
typedef struct { uint64_t predecessor; unsigned actor; char name[EFS_HISTORY_NAME+1]; } efs_history;
enum { EFS_FILE_LEASES=64, EFS_LEASE_EXTENTS=4096 };
enum { EFS_FILE=1, EFS_DIR=2 };
/* A streamed object is bounded by contiguous free space and the page count. */
#define EFS_STREAM_MAX (EFS_MAX_BLOCKS*EFS_BLOCK)
enum efs_reason { EFS_DIAG_NONE, EFS_DIAG_ENTRIES, EFS_DIAG_DRAFT, EFS_DIAG_SPACE,
                  EFS_DIAG_EXTENTS, EFS_DIAG_GENERATION, EFS_DIAG_SIZE,
                  EFS_DIAG_STAGE_IO, EFS_DIAG_PREPARE_IO, EFS_DIAG_PUBLICATION, EFS_DIAG_PINS, EFS_DIAG_RECOVERY_FENCE };
typedef struct {
    enum efs_reason reason;
    uint64_t required, available, target_generation;
    unsigned draft_retained, must_remount;
} efs_diag;
/* created and modified are UTC nanoseconds, 0 when unknown; timed says
   whether the volume records times at all. */
typedef struct { uint64_t size; unsigned kind; uint64_t created, modified; unsigned timed; } efs_info;
typedef enum { EFS_OK=0, EFS_IO, EFS_FORMAT, EFS_PATH_ERROR, EFS_MISSING,
               EFS_EXISTS, EFS_KIND, EFS_LIMIT, EFS_STATE, EFS_STOP, EFS_UNSUPPORTED, EFS_DENIED, EFS_STALE } efs_rc;
typedef struct {
    void *ctx;
    uint64_t blocks;
    int (*read)(void *,uint64_t,void *);
    int (*write)(void *,uint64_t,const void *);
    /* A null flush requires a null write callback and is a trusted adapter
       assertion that every read comes from an already-durable view. */
    int (*flush)(void *);
} efs_device;
typedef struct { uint32_t logical, count; uint64_t physical; } efs_run;
typedef struct {
    uint64_t id, size; /* id is a volume-local locator, not an object ID */
    efs_oid oid;
    uint32_t kind, nr, first;
    uint64_t created, modified; /* EFS_FEATURE_TIMES only; 0 is unknown */
} efs_object;
typedef struct {
    /* The namespace key is (parent, name), the name being path after its
       last '/'; bindings are ordered by path. */
    char path[EFS_PATH];
    uint64_t parent, object;
} efs_binding;
typedef struct { char path[EFS_PATH]; uint64_t size; unsigned kind, nr; } efs_entry_info;
/* A child pointer: the block, its checksum and how many records it covers. */
typedef struct { uint64_t block; uint32_t crc, count; } efs_ptr;
typedef struct {
    unsigned nleaf[EFS_TREES], nindex[EFS_TREES];
    efs_ptr index[EFS_TREES][EFS_INDEX_MAX];
    efs_ptr leaf[EFS_LEAF_TOTAL]; /* per tree, from efs_leaf_base() */
} efs_layout;
/* A root's header: everything but its records. A root that is not in use
   is kept as its header and decoded from disk when it is read. */
#define EFS_ROOT_HEAD \
    uint64_t gen; unsigned n, nobj, nrun, readonly; uint8_t id[16]; \
    uint64_t compat, rocompat, incompat, next_object; \
    unsigned namespace_mode, times; \
    uint64_t published; /* EFS_FEATURE_TIMES only; 0 is unknown */ \
    efs_oid root_oid; \
    uint8_t lineage[16]; \
    uint64_t lineage_since; \
    efs_history history; \
    efs_layout layout;
typedef struct { EFS_ROOT_HEAD } efs_head;
/* Objects are sorted by locator; each object's runs are contiguous from first. */
typedef struct { EFS_ROOT_HEAD
                 efs_binding bindings[EFS_ENTRIES]; efs_object objects[EFS_ENTRIES];
                 efs_run runs[EFS_EXTENTS]; } efs_root;
typedef struct {
    efs_object object;
    efs_oid root_oid;
    uint64_t gen, serial;
    unsigned references, namespace_mode, times;
} efs_file_lease;
typedef struct {
    uint64_t object;
    uint32_t page;
    unsigned used;
} efs_dirty;
typedef struct {
    efs_device dev;
    efs_entropy entropy;
    void *entropy_ctx;
    efs_clock clock;
    void *clock_ctx;
    unsigned active, ready, editing, touched;
    efs_diag diag;
    struct { unsigned state; uint64_t base,size,written,object; } stream;
    _Alignas(EFS_BLOCK) uint8_t stream_page[EFS_BLOCK];
    char scope[EFS_PATH];
    /* Three roots are held in full: the mounted root, the draft, and a
       slot that holds whichever other retained root was last decoded (the
       previous generation, a pin, the snapshot), or the publication being
       prepared. The others are kept as headers. */
    efs_root cur, overlay, slot;
    unsigned slot_holds; /* EFS_SLOT_* */
    efs_head prev, archived[EFS_PIN_COUNT], leased;
    char lease_scope[EFS_PATH];
    uint64_t lease_serial, snapshot_serial;
    efs_file_lease files_held[EFS_FILE_LEASES];
    efs_run lease_runs[EFS_LEASE_EXTENTS];
    unsigned nlease_runs;
    uint64_t mount_serial; /* lifetime of this zero-initialized efs object */
    uint64_t data_end;
    efs_pin pins[EFS_PIN_COUNT], retired[EFS_PIN_COUNT];
    unsigned pin_damaged, track_history;
    uint64_t restore_source;
    /* Set by mount when writes were withheld only because the other bank or
       superblock is damaged and might have held a newer namespace
       publication. held is the device as mounted, before write and flush
       were withdrawn; efs_namespace_accept_surviving restores them. */
    unsigned quarantine;
    /* Set by mount when a bank or superblock failed to load and might have
       held a newer publication than the one mounted, on any volume; cleared
       by the next publication, which overwrites that bank. While set, the
       absence of something (a receipt) does not prove it never committed. */
    unsigned newer_lost;
    unsigned lineage_state; /* 0: published, 1: needed, 2: drawn */
    uint8_t next_lineage[16];
    /* Deny reuse only; never authorizes or describes a mounted view. */
    uint8_t lost_lineage[16];
    /* The crash area is reserved: the mounted root has the feature, or a
       superblock that may be newer declares it (its tree damaged). The
       allocation boundary follows this, never an uncommitted draft. */
    unsigned crash_reserved;
    efs_device held;
    uint8_t chain[32+EFS_BLOCK];
    efs_dirty dirty[EFS_DIRTY_PAGES];
    /* Objects replaced in this draft. A replacement is a content change
       even when it leaves no page (an empty file replaced by an empty
       one), so the timestamp code cannot infer it from dirty pages. */
    uint64_t replaced[EFS_ENTRIES];
    unsigned nreplaced;
    _Alignas(EFS_BLOCK) uint8_t pages[EFS_DIRTY_PAGES][EFS_BLOCK];
    _Alignas(EFS_BLOCK) uint8_t buf[EFS_BLOCK];
    _Alignas(EFS_BLOCK) uint8_t leaf[EFS_BLOCK];
    _Alignas(EFS_BLOCK) uint8_t other[EFS_BLOCK];
    /* Scratch: blocks owned by retained trees, blocks seen while loading one
       tree, identities being checked or drawn, and per-object values. */
    uint64_t occupied[EFS_MAX_BLOCKS/64], seen[EFS_MAX_BLOCKS/64];
    /* Blocks of the roots kept as headers (the previous generation, the
       pins and the snapshot) and the first 8 bytes of their identities,
       sorted: a match makes a new identity be drawn again. pins_stale
       defers rebuilding the pins' after a retirement; the old set is a
       superset, with room for one more pin. */
    uint64_t prev_map[EFS_MAX_BLOCKS/64], pins_map[EFS_MAX_BLOCKS/64], lease_map[EFS_MAX_BLOCKS/64];
    uint64_t prev_oids[EFS_ENTRIES+1], pin_oids[(EFS_PIN_COUNT+1)*(EFS_ENTRIES+1)], lease_oids[EFS_ENTRIES+1];
    unsigned nprev_oids, npin_oids, nlease_oids, pins_stale;
    efs_oid oids[EFS_ENTRIES+1];
    uint64_t scratch[EFS_ENTRIES];
    /* Blocks drawn for the metadata of the publication being prepared. */
    uint64_t fresh[EFS_LEAF_TOTAL+EFS_TREES*EFS_INDEX_MAX];
    unsigned nfresh;
} efs;
typedef int (*efs_prepublished)(void *);
uint32_t efs_crc(const void *,size_t);
int efs_media_uuid(const uint8_t *,const uint8_t [16]);
/* Zero-initialize the mount object before its first use; retain it on remount. */
efs_rc efs_mount(efs *,efs_device);
efs_rc efs_mount_expected(efs *,efs_device,const uint8_t [16]);
uint64_t efs_generation(const efs *);
efs_rc efs_begin(efs *,const char *);
void efs_discard(efs *);
efs_rc efs_create(efs *,const char *,unsigned);
efs_rc efs_unlink(efs *,const char *);
efs_rc efs_write(efs *,const char *,uint64_t,const void *,size_t);
efs_rc efs_read(efs *,unsigned,const char *,uint64_t,void *,size_t,size_t *);
efs_rc efs_stat(const efs *,unsigned,uint64_t,const char *,efs_info *);
efs_rc efs_read_version(efs *,uint64_t,const char *,uint64_t,void *,size_t,size_t *);
/* Trusted resident only. A serial belongs to this mount and one open file.
 * It is invalid after close, remount or uncertain publication. */
efs_rc efs_lease_open(efs *,const char *,uint64_t *,efs_info *);
efs_rc efs_lease_read(efs *,uint64_t,uint64_t,void *,size_t,size_t *);
efs_rc efs_lease_stat(const efs *,uint64_t,efs_info *);
efs_rc efs_lease_retain(efs *,uint64_t);
efs_rc efs_lease_close(efs *,uint64_t);
/* Trusted resident only. A single boot-local immutable directory view can
   coexist with file leases. No payload is copied; extents stay reserved until
   close, remount or uncertain publication. These calls never use live names. */
efs_rc efs_snapshot_open(efs *,const char *,uint64_t *);
efs_rc efs_snapshot_stat(const efs *,uint64_t,const char *,efs_info *);
efs_rc efs_snapshot_read(efs *,uint64_t,const char *,uint64_t,void *,size_t,size_t *);
efs_rc efs_resize(efs *,const char *,uint64_t);
efs_rc efs_replace(efs *,const char *,const void *,size_t);
/* For what a trusted resident adds to a finished draft at publication (its
   receipt ledger). Ordinary writes stage at most EFS_RAM_PAGES and never
   take the EFS_RESERVED_PAGES, so a draft that was accepted leaves room. */
efs_rc efs_replace_reserved(efs *,const char *,const void *,size_t);
int efs_has_pin(const efs *,uint64_t);
unsigned efs_pin_available(const efs *);
void efs_track_history(efs *,int);
int efs_history_enabled(const efs *);
int efs_history_read(const efs *,uint64_t,efs_history *);
efs_rc efs_history_actor(efs *,unsigned,const char *);
efs_rc efs_restore_work(efs *,uint64_t);
/* Ordinary, currently allocatable blocks; excludes both roots, pins,
 * leases and reserved areas. A read-only or editing mount refuses.
 * Advisory only: caller needs exclusive access until its writes complete. */
int efs_has_free_data_blocks(efs *,unsigned);
efs_rc efs_pin_current(efs *,efs_pin *,efs_prepublished,void *);
/* Exclusive maintenance only: no attached service/reader sessions and all
 * external durable roots supplied by the owner. Not a worker capability. */
efs_rc efs_retire_pin(efs *,const efs_pin *,const efs_pin *,size_t);
efs_rc efs_read_pin(efs *,const efs_pin *,const char *,uint64_t,void *,size_t,size_t *);
/* A retained root (the mounted one, the previous generation or a pin),
   decoded if need be. Valid until the next call into the filesystem. */
const efs_root *efs_retained_root(efs *,uint64_t generation);
efs_rc efs_checkpoint(efs *);
efs_rc efs_stream_begin(efs *,const char *,uint64_t);
efs_rc efs_stream_push(efs *,const void *,size_t);
efs_rc efs_stream_finish(efs *);
int efs_entry(const efs *,unsigned,unsigned,efs_entry_info *);
/* Trusted resident only. Mount clears the entropy provider; bind it again
   after remount. Enable/upgrade on a root-scoped draft. Only a committed
   random-ID root provides durable identities; draft IDs are provisional. */
void efs_set_entropy(efs *,efs_entropy,void *);
efs_rc efs_namespace_enable(efs *);
/* Recovery quarantine. A namespace volume whose other superblock or root
   bank is damaged mounts read-only, because the damaged copy might have
   been a newer publication. efs_namespace_quarantined reports that state.
   efs_namespace_accept_surviving is trusted maintenance, never a worker
   operation: it discards whatever the damaged side held and republishes
   the surviving generation as the next one, so later mounts are writable.
   It refuses pin damage, read-only feature flags and sequential-ID volumes,
   and requires a mounted, writable device with no open draft or stream.
   The hook behaves as in efs_commit. On failure the quarantine remains. */
int efs_namespace_quarantined(const efs *);
/* The mounted view may be older than the newest publication (see
   newer_lost): absence in it is not evidence. */
int efs_view_may_be_rolled_back(const efs *);
/* Legacy lineage is all zero with since=0. A pending lineage has no
   published generation yet (since=0). Entropy is drawn only when a new
   lineage is needed: by efs_lineage, or by the next touched commit if
   nothing drew it first. A refused draw leaves the volume unwritable. */
efs_rc efs_lineage(efs *,uint8_t [16],uint64_t *);
int efs_lineage_current(const efs *,const uint8_t [16]);
int efs_lineage_changed(const efs *);
efs_rc efs_namespace_accept_surviving(efs *,efs_prepublished,void *);
efs_rc efs_identity(const efs *,unsigned,uint64_t,const char *,efs_oid *);
/* Trusted resident target for file capabilities, never a bearer handle.
 * Resolve once at grant time, then use committed objects without names. */
typedef struct {
    uint8_t volume[16], lineage[16];
    efs_oid root, object;
    uint64_t minimum_generation;
} efs_target;
efs_rc efs_target_file(const efs *,const char *,efs_target *);
/* A directory grant pins both its stable object identity and binding. A
 * replacement at the name, a moved directory, or lineage loss is not valid. */
efs_rc efs_target_directory(const efs *,const char *,efs_target *);
efs_rc efs_directory_current(const efs *,const char *,const efs_target *);
efs_rc efs_single_file(const efs *,unsigned,const char *);
efs_rc efs_target_stat(const efs *,const efs_target *,efs_info *);
efs_rc efs_target_read(efs *,const efs_target *,uint64_t,void *,size_t,size_t *);
/* Mutation under a trusted root draft. Never resolves a name or creates a file. */
efs_rc efs_target_write(efs *,const efs_target *,uint64_t,const void *,size_t);
efs_rc efs_target_stream_begin(efs *,const efs_target *,uint64_t);
efs_rc efs_target_replace(efs *,const efs_target *,const void *,size_t);
/* Timestamps (EFS_FEATURE_TIMES). Trusted resident only; mount clears the
   clock, so bind it again after every mount. Each commit reads the clock
   once: that is the generation's publication time, the creation time of
   objects first published in it, and the modification time of objects
   whose contents it changed. Renames and links change no object time.
   Without a clock, or when it reports 0, those times are recorded as
   unknown. Enabling is a root-scoped draft operation that needs a clock
   reporting a time; existing objects keep unknown times. Older readers
   refuse the volume. */
void efs_set_clock(efs *,efs_clock,void *);
efs_rc efs_times_enable(efs *);
/* The publication time of a generation (0 = current), 0 when unknown. */
efs_rc efs_published(const efs *,uint64_t,uint64_t *);
/* Crash area (EFS_FEATURE_CRASH): EFS_CRASH_BLOCKS raw blocks that the
   filesystem never allocates, just below the pin area (or below the last
   superblock without pins). A kernel writes a crash dump there without
   going through the filesystem, and imports it on the next boot. Enabling
   is a root-scoped draft with no other change, and is refused when any
   retained root, pin or lease still owns a block in the area. Older
   readers refuse the volume. */
efs_rc efs_crash_enable(efs *);
/* The published area's first block and count. A recovery-only reservation
   is not usable and returns EFS_UNSUPPORTED. */
efs_rc efs_crash_area(const efs *,uint64_t *base,uint64_t *blocks);
efs_rc efs_rename(efs *,const char *,const char *);
efs_rc efs_link(efs *,const char *,const char *);
/* Hook observes the data+metadata durability fence. Returning 0 stops before
 * publication (test harness). Return EFS_IO after uncertain publication:
 * remount is then mandatory. Do not run from concurrent/reentrant callers. */
efs_rc efs_commit(efs *,efs_prepublished,void *);
/* For a touched RAM draft, call after all preparation/allocation checks but
 * before the first commit I/O. Refusal (0) leaves the draft open and makes
 * no filesystem writes. The callback must not change this mount or draft.
 * This does not fence writes made earlier by the streaming API. */
efs_rc efs_commit_before_write(efs *,efs_prepublished,void *);
#endif
