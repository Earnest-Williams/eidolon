#ifndef EIDOLON_FRAME_POOL_H
#define EIDOLON_FRAME_POOL_H
#include <stdint.h>
enum { FP_BYTES=4096, FP_FRAMES=8, FP_FRAMES_MAX=1u<<24, FP_ACCOUNTS=32, FP_CAPACITY=5120, FP_NATIVE_IMAGE_FRAMES=1024,
       FP_NATIVE_STACK_FRAMES=256, FP_NATIVE_MAIL_FRAMES=2,
       FP_NATIVE_TABLE_FRAMES=8,
       /* Leaf page tables for the whole 512 MiB program range. */
       FP_NATIVE_LEAF_FRAMES=256,
       FP_NATIVE_FIXED_FRAMES=FP_NATIVE_IMAGE_FRAMES+FP_NATIVE_STACK_FRAMES+
                              FP_NATIVE_MAIL_FRAMES+FP_NATIVE_TABLE_FRAMES,
       FP_NATIVE_CODEC_FRAMES=42,
       FP_NATIVE_POOL_FRAMES=FP_CAPACITY+FP_NATIVE_FIXED_FRAMES+FP_NATIVE_LEAF_FRAMES+21,
       FP_MAX_FRAMES=FP_NATIVE_POOL_FRAMES+FP_NATIVE_CODEC_FRAMES,
       FP_NATIVE_BROKER_CODE_FRAMES=4,
       FP_NATIVE_BROKER_SLOT_FRAMES=6+1+FP_NATIVE_BROKER_CODE_FRAMES,
       FP_INTEGRATED_FRAMES=FP_MAX_FRAMES+2*FP_NATIVE_BROKER_SLOT_FRAMES };
enum fp_state { FP_ZERO, FP_OWNED, FP_QUARANTINE, FP_DIRTY, FP_FRESH };
typedef struct { unsigned index; uint64_t owner, serial; } fp_lease;
typedef struct {
    uint64_t owner, serial, dma, borrower, loan;
    enum fp_state state;
    unsigned mapped, loan_mapped;
} fp_record;
typedef struct { uint64_t owner; unsigned limit, reserve; uint64_t parent; } fp_budget;
typedef struct {
    unsigned limit, reserve, owned, dirty, quarantined, subtree_used, delegated;
} fp_usage;
/* A run of frames in one state lives in the slot of its first frame, so
   splitting and joining runs moves nothing. bits belongs to the index of
   run starts, which borrows one word from each of the first slots. */
typedef struct { unsigned first,count; fp_record record; uint64_t bits; } fp_run;
enum { FP_LEVELS=4 };
typedef uint8_t *(*fp_resolve)(const void *,unsigned);
typedef struct {
    fp_run small[FP_FRAMES], *runs;
    /* Level 0 has a bit per frame, set where a run starts. Each level
       above has a bit per word of the level below, set where that word
       is not zero. level_at is the slot holding a level's first word. */
    unsigned levels, level_at[FP_LEVELS];
    unsigned frames, used, reserve;
    uint64_t recovery;
    fp_resolve resolve;
    const void *context;
    uint64_t sequence, dma_sequence, loan_sequence, incarnation_sequence;
    fp_budget budgets[FP_ACCOUNTS];
    unsigned budget_count, closed;
} fp_pool;
/* Trusted resident, synchronous, one allocator and a single CPU mapping per
 * lease. Owner IDs name sandbox instances, not reusable task slots. */
void fp_init(fp_pool *,uint8_t backing[FP_FRAMES][FP_BYTES]);
/* At most FP_FRAMES_MAX frames. Supply one descriptor slot per frame to
 * guarantee that all admitted pages can diverge, even during recovery.
 * The immutable resolver must return distinct resident addresses. Fresh
 * physical pages are scrubbed only when first granted. The final reserve
 * pages are available only to the seed's fixed recovery owner. */
int fp_init_spans(fp_pool *,fp_run *,unsigned frames,unsigned slots,
                  fp_resolve,const void *,unsigned reserve,uint64_t recovery);
uint8_t *fp_physical(const fp_pool *,unsigned);
int fp_info(const fp_pool *,fp_lease,fp_record *);
/* The live lease of an owned frame, rebuilt from the pool's own record:
 * the resident keeps no copy of it. Refuses frames the owner does not
 * hold in the owned state. */
int fp_lease_at(const fp_pool *,unsigned index,uint64_t owner,fp_lease *);
/* Install a complete bounded budget table before the first allocation.
 * Parent zero denotes a root; list each parent before its children.
 * Owner IDs in [2^62,2^63) are reserved for dynamic child accounts.
 * The M74 unmetered fixture is retained when no table is installed. */
int fp_configure(fp_pool *,const fp_budget *,unsigned);
int fp_usage_read(const fp_pool *,uint64_t,fp_usage *);
/* Release unused promises after all live leases are retired. Dirty and
 * quarantined pages stay on the closed account until scrubbed. A child
 * retains its full delegation while any charge remains. */
int fp_close_budget(fp_pool *,uint64_t);
/* Single root without children, drained and with backing available.
 * No state changes on refusal. The caller supplies a fresh, monotonically
 * increasing incarnation identity. */
int fp_renew_root(fp_pool *,uint64_t old_owner,uint64_t new_owner);
/* Atomically admit a new child and grant its fixed frames. Its parent
 * can itself be a dynamic incarnation. Refusal changes
 * neither budget, identity counter, nor output. IDs are never recycled. */
int fp_open_incarnation(fp_pool *,uint64_t parent,unsigned limit,unsigned reserve,
                        unsigned fixed,uint64_t *owner,fp_lease *out);
int fp_drop_incarnation(fp_pool *,uint64_t owner);
/* Atomic batch: on refusal, sequence, leases and output are unchanged. */
int fp_take_many(fp_pool *,uint64_t,unsigned,fp_lease *);
int fp_take(fp_pool *,uint64_t,fp_lease *);
uint8_t *fp_map(fp_pool *,fp_lease);
/* Call only after the resident has removed the PTE and ended CPU access. */
int fp_unmapped(fp_pool *,fp_lease);
uint64_t fp_dma_pin(fp_pool *,fp_lease);
/* Call only after the device-side access named by this grant has ended. */
int fp_dma_done(fp_pool *,fp_lease,uint64_t);
/* One read-only borrower per frame. The resident must issue only an NX,
 * read-only PTE from fp_loan_map, and end CPU access before acknowledging
 * unmap. Owner charge stays in place; DMA grants are treated as writable.
 * All calls are resident-only; owner leases and tokens are pool-local. */
uint64_t fp_loan_grant(fp_pool *,fp_lease,uint64_t borrower);
const uint8_t *fp_loan_map(fp_pool *,fp_lease,uint64_t borrower,uint64_t token);
int fp_loan_unmapped(fp_pool *,fp_lease,uint64_t borrower,uint64_t token);
int fp_loan_revoke(fp_pool *,fp_lease,uint64_t token);
int fp_retire(fp_pool *,fp_lease);
/* Reclaim just this retired lease. Refusal leaves the pool unchanged.
 * Use for owner teardown; fp_scrub is an allocator-wide maintenance sweep. */
int fp_scrub_lease(fp_pool *,fp_lease);
/* A strictly ascending list of distinct frame indices for one owner.
 * Validate every lease before changing anything. Resident calls are
 * serialized; keep the list stable and outside the frames it frees. */
int fp_scrub_many(fp_pool *,uint64_t owner,const fp_lease *,unsigned);
unsigned fp_scrub(fp_pool *,unsigned);
/* Who owns which frames: totals by state, and per owner the frames it
 * holds in each state, its DMA grants and loans out, ordered by frames held
 * (largest first, up to max rows; *more counts the owners left out).
 * Read-only and bounded, so a crash handler can call it on a pool it
 * cannot trust: returns 0, with nothing filled, if the run table is
 * inconsistent. */
typedef struct { uint64_t owner; unsigned owned, quarantined, dirty, dma, loaned; } fp_owner_row;
typedef struct {
    unsigned frames, runs, fresh, zero, owned, quarantined, dirty, dma, loaned, owners, more;
} fp_summary;
int fp_summarize(const fp_pool *,fp_summary *,fp_owner_row *rows,unsigned max);
#endif
