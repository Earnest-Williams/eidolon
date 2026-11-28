#ifndef EFS_WORKER_DEMO_H
#define EFS_WORKER_DEMO_H
#include "efs_worker.h"
enum { EWD_SIZE=320*1024+119 };
/* Shared scripted workload for the forked peer and freestanding QEMU profile. */
typedef ew_reply (*ew_exchange)(void *,const ew_request *);
int ew_demo(ew_request *,ew_exchange,void *,unsigned,uint64_t *);
unsigned ew_byte(uint64_t);
#endif
