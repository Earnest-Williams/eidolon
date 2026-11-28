#ifndef EID_DISPATCH_H
#define EID_DISPATCH_H
#include "eid_ipc.h"
#include "../src/efs_service_internal.h"
void eid_dispatch(efs *,efs_service *,uint64_t,const char *,es_transaction *,int *,
                  const ei_request *,ei_reply *);
#endif
