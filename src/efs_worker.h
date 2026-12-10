#ifndef EFS_WORKER_H
#define EFS_WORKER_H
#include "efs_service.h"
/* Typed messages for a same-ABI local test transport, not an on-disk/network
 * wire ABI. The transport supplies owner outside the untrusted request. */
enum { EW_BEGIN=1, EW_CREATE, EW_OPEN, EW_STREAM, EW_PUSH, EW_FINISH, EW_SEAL,
       EW_PUBLISH, EW_STAT };
enum { EW_PAYLOAD=4096, EW_NAME=128 };
typedef struct {
    uint64_t txn, object, arg;
    unsigned op, n;
    char path[EW_NAME];
    uint8_t data[EW_PAYLOAD];
} ew_request;
typedef struct {
    int rc;
    unsigned reason, draft_retained, must_remount;
    uint64_t token, value, required, available, target_generation;
} ew_reply;
ew_reply ew_dispatch(efs_service *,uint64_t,const ew_request *);
#endif
