#ifndef EIDOLON_BROKER_FILES_H
#define EIDOLON_BROKER_FILES_H
#include "broker.h"
typedef struct {
    uint64_t value,proposal;
    unsigned existing,mutation,slot;
    size_t ledger_size,path_size,n;
    char path[EFS_PATH];
    uint8_t fingerprint[32],data[B_DATA];
} bf_plan;
#ifdef EIDOLON_BROKER_MULTI
int bf_init(efs *);
int bf_same_namespaces(efs *);
uint64_t bf_namespace(unsigned);
unsigned bf_new_namespace(efs *,unsigned);
void bf_revoke(unsigned);
#endif
int bf_probe(efs *,unsigned lanes,uint64_t *);
unsigned bf_prepare(efs *,unsigned,uint64_t,const b_message *,bf_plan *);
unsigned bf_stage(efs *,unsigned,const b_message *,const bf_plan *);
void bf_complete(unsigned,uint64_t,const b_message *,const bf_plan *);
#endif
