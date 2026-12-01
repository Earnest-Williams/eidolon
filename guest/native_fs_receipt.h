#ifndef EIDOLON_NATIVE_FS_RECEIPT_H
#define EIDOLON_NATIVE_FS_RECEIPT_H
#include "../src/efs.h"
#include "../shell/eid_ipc.h"
#include "../src/lifecycle.h"
enum { NF_RECEIPT_OK, NF_RECEIPT_ABSENT, NF_RECEIPT_STORAGE, NF_RECEIPT_LIMIT, NF_RECEIPT_CONFLICT, NF_RECEIPT_RETIRED };
void nf_digest(uint8_t [32],const ei_request *);
void nf_target_digest(uint8_t [32],const efs_target *,unsigned,uint64_t,const void *,size_t);
int nf_target_writable(const efs *,const efs_target *);
/* time, when not null, receives the receipt's staging time: UTC
   nanoseconds, 0 when unknown (including every version 1 record). */
unsigned nf_receipt(efs *,uint64_t id,const uint8_t *digest,uint64_t *generation,uint64_t *highest,
                    uint64_t *time);
/* A staged ID must exceed the ledger's bound (its newest key or floor) by at
   most this much, so a publication lost to rollback can only have spent IDs
   in one window above the surviving bound. */
#define NF_RECEIPT_WINDOW UINT64_C(4294967296)
unsigned nf_receipt_stage(efs *,uint64_t id,const uint8_t [32],uint64_t time);
/* efs_set_rollback_fence hook, ctx the efs: in a view that may have rolled
   back, raise the draft ledger's floor over the window the lost publication
   may have spent, so those IDs stay unknown and unusable once the lost bank
   is overwritten. */
int nf_receipt_fence(void *);
/* What a receipt query says about the operation behind an ID (F3):
   present is committed; absent above the ledger's bound means it never
   committed and may be retried; a conflicting digest means this request is
   not the one committed under the ID; retired (at or below the bound,
   including every ID a rolled-back publication may have spent) or an
   unreadable ledger cannot resolve it. */
static inline enum lc_operation nf_receipt_state(unsigned rc) {
    if(rc==NF_RECEIPT_OK) return LC_COMMITTED;
    return rc==NF_RECEIPT_ABSENT || rc==NF_RECEIPT_CONFLICT?LC_FAILED:LC_UNKNOWN;
}
#endif
