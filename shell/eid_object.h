#ifndef EIDOLON_OBJECT_H
#define EIDOLON_OBJECT_H
#include "../src/efs.h"
enum { EO_HEADER=16 };
/* One version-pinned package pool; the EFS pathname index is keyed by the
   decoded hash, never by the encoding or by a physical address. */
int eo_pool(efs *,unsigned);
int eo_pool_open_draft(efs *);
int eo_put(efs *,const uint8_t [32],const uint8_t *,size_t,uint8_t *,size_t);
int eo_read(efs *,unsigned,const uint8_t [32],size_t,uint8_t *,size_t);
#ifdef EIDOLON_PKG_RECODE
typedef struct {
    uint64_t serial, stored;
    size_t size;
    unsigned mode;
    uint8_t digest[32];
} eo_hold;
/* The caller is the serial controller, not a package worker. */
int eo_hold_open(efs *,const uint8_t [32],eo_hold *);
int eo_hold_finish(efs *,eo_hold *,uint8_t *,size_t);
int eo_hold_drop(efs *,eo_hold *);
int eo_verify(efs *,const uint8_t [32],uint8_t *,size_t,unsigned *);
int eo_recode(efs *,const uint8_t [32],const char *,uint8_t *,size_t,efs_prepublished);
const char *eo_mode_name(unsigned);
#endif
#endif
