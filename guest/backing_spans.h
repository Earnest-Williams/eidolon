#ifndef EIDOLON_BACKING_SPANS_H
#define EIDOLON_BACKING_SPANS_H
#include "../src/handoff.h"

enum { BP_PAGE=4096, BP_SPANS=32 };
typedef struct { uint64_t base; unsigned first, count; } bp_span;
typedef struct { bp_span span[BP_SPANS]; unsigned used, pages; } bp_plan;
/* A successful plan contains exactly pages frames. Granularity and gap are
 * in pages; zero granularity means use each eligible descriptor as-is.
 * Output stays unchanged on refusal. No physical frame is touched. */
int bp_select(const eidolon_handoff *,unsigned pages,unsigned granularity,unsigned gap,bp_plan *);
/* Every eligible frame, up to max, in as many spans as fit (BP_SPANS).
 * Fails only on a malformed map or when fewer than min frames qualify.
 * Output stays unchanged on refusal. */
int bp_select_all(const eidolon_handoff *,unsigned min,unsigned max,bp_plan *);
/* Remove pages physically contiguous frames from the end of the last span
 * that holds them and renumber the rest; *base names the removed range.
 * The plan is unchanged on refusal. */
int bp_carve(bp_plan *,unsigned pages,uint64_t *base);
/* Keep only the first pages frames. */
int bp_trim(bp_plan *,unsigned pages);
uint64_t bp_address(const bp_plan *,unsigned index,unsigned *span);
int bp_index(const bp_plan *,uint64_t physical,unsigned *index);
#endif
