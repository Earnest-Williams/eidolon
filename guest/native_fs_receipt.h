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
unsigned nf_receipt_stage(efs *,uint64_t id,const uint8_t [32],uint64_t time);
/* Absence is not a retry signal: an earlier publication may have been lost. */
static inline enum lc_operation nf_receipt_state(unsigned rc) {
    if(rc==NF_RECEIPT_OK) return LC_COMMITTED;
    return rc==NF_RECEIPT_CONFLICT?LC_FAILED:LC_UNKNOWN;
}
#endif
