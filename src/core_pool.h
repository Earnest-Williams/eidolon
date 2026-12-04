#ifndef EIDOLON_CORE_POOL_H
#define EIDOLON_CORE_POOL_H
#include <stdint.h>

enum { CP_POOLS=8, CP_DEDICATED=1, CP_QUOTA, CP_LEND=1, CP_BORROW=2, CP_ISOLATED=4,
       CP_MILLI=1000, CP_TICK_NS=16, CP_PERIOD_TICKS=6250000, CP_SLICE_TICKS=125000,
       CP_TIMER_SAMPLES=5 };
#define CP_PERIOD_NS UINT64_C(100000000)
typedef struct {
    unsigned kind,mask,quota,flags,next_quota;
    uint64_t epoch;
    unsigned reserved;
} cp_pool;
typedef struct { uint64_t ns; unsigned counts; } cp_timer_sample;
typedef struct { uint64_t scale; } cp_timer;
int cp_timer_calibrate(cp_timer *,const cp_timer_sample *,unsigned);
unsigned cp_timer_load(cp_timer,unsigned);
unsigned cp_timer_charge(cp_timer,unsigned,unsigned);
typedef struct { unsigned usable,shared; cp_pool pools[CP_POOLS]; } cp_table;
typedef struct { unsigned id,slot,ticks,borrowed,quota; uint64_t epoch; } cp_slice;

int cp_set_shared(cp_table *,unsigned);
int cp_set_dedicated(cp_table *,unsigned,unsigned,unsigned);
int cp_set_quota(cp_table *,unsigned,unsigned,unsigned,uint64_t);
int cp_drop(cp_table *,unsigned);
unsigned cp_owner(const cp_table *,unsigned);
int cp_has_guarantee(cp_table *,unsigned,uint64_t);
int cp_offer(cp_table *,unsigned,unsigned,unsigned,uint64_t,int,cp_slice *);
void cp_return(cp_table *,const cp_slice *,unsigned,uint64_t);
#endif
