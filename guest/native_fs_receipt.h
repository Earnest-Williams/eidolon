#ifndef EIDOLON_NATIVE_FS_RECEIPT_H
#define EIDOLON_NATIVE_FS_RECEIPT_H
#include "../src/efs.h"
#include "../shell/eid_ipc.h"
enum { NF_RECEIPT_OK, NF_RECEIPT_ABSENT, NF_RECEIPT_STORAGE, NF_RECEIPT_LIMIT, NF_RECEIPT_CONFLICT, NF_RECEIPT_RETIRED };
void nf_digest(uint8_t [32],const ei_request *);
void nf_target_digest(uint8_t [32],const efs_target *,unsigned,uint64_t,const void *,size_t);
int nf_target_writable(const efs *,const efs_target *);
unsigned nf_receipt(efs *,uint64_t id,const uint8_t *digest,uint64_t *generation,uint64_t *highest);
unsigned nf_receipt_stage(efs *,uint64_t id,const uint8_t [32]);
#endif
