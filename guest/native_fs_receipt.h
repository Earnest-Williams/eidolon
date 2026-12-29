#ifndef EIDOLON_NATIVE_FS_RECEIPT_H
#define EIDOLON_NATIVE_FS_RECEIPT_H
#include "../src/efs.h"
#include "../shell/eid_ipc.h"
#include "../src/lifecycle.h"
/* The receipt ledger at its largest: it joins every published capability
   draft in the same EidolonFS transaction, on pages no draft can take. */
enum { NF_LEDGER_BYTES=8+64*72, NF_LEDGER_PAGES=(NF_LEDGER_BYTES+EFS_BLOCK-1)/EFS_BLOCK };
_Static_assert((int)NF_LEDGER_PAGES<=(int)EFS_RESERVED_PAGES,"a full draft leaves the ledger its pages");
enum { NF_RECEIPT_OK, NF_RECEIPT_ABSENT, NF_RECEIPT_STORAGE, NF_RECEIPT_LIMIT, NF_RECEIPT_CONFLICT, NF_RECEIPT_RETIRED, NF_RECEIPT_STALE };
void nf_digest(uint8_t [32],const ei_request *);
void nf_target_digest(uint8_t [32],const efs_target *,unsigned,uint64_t,const void *,size_t);
void nf_dir_seed(uint8_t [32],const efs_target *,const char *,unsigned working_copy);
void nf_dir_digest(uint8_t [32],unsigned,const char *,const void *,size_t);
int nf_target_writable(const efs *,const efs_target *);
/* time, when not null, receives the receipt's staging time: UTC
   nanoseconds, 0 when unknown (including every version 1 record). */
unsigned nf_receipt(efs *,const uint8_t [16],uint64_t id,const uint8_t *digest,uint64_t *generation,uint64_t *highest,
                    uint64_t *time);
unsigned nf_receipt_stage(efs *,const uint8_t [16],uint64_t id,const uint8_t [32],uint64_t time);
static inline enum lc_operation nf_receipt_state(unsigned rc,int current) {
    enum lc_receipt finding=rc==NF_RECEIPT_OK?LC_RECEIPT_PRESENT:
        rc==NF_RECEIPT_CONFLICT?LC_RECEIPT_CONFLICT:
        rc==NF_RECEIPT_ABSENT?LC_RECEIPT_ABSENT:
        rc==NF_RECEIPT_RETIRED?LC_RECEIPT_RETIRED:LC_RECEIPT_UNREADABLE;
    return lc_receipt(finding,current);
}
#endif
