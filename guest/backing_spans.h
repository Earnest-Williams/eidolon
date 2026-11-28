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
uint64_t bp_address(const bp_plan *,unsigned index,unsigned *span);
int bp_index(const bp_plan *,uint64_t physical,unsigned *index);
#endif
