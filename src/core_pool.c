#include "core_pool.h"

#define CP_TIMER_UNIT UINT64_C(65536)
#define CP_CHARGE_UNIT (CP_TICK_NS*CP_TIMER_UNIT)
_Static_assert((uint64_t)CP_PERIOD_TICKS*CP_TICK_NS==CP_PERIOD_NS, "pool accounting period");

int cp_timer_calibrate(cp_timer *timer,const cp_timer_sample *samples,unsigned count) {
    uint64_t rates[CP_TIMER_SAMPLES];
    unsigned n=0;
    timer->scale=0;
    if(count>CP_TIMER_SAMPLES) return 0;
    for(unsigned i=0;i<count;i++) {
        const cp_timer_sample s=samples[i];
        if(s.ns<UINT64_C(1000000) || s.ns>UINT64_C(20000000) || s.counts<32) continue;
        const uint64_t rate=(s.ns*CP_TIMER_UNIT+s.counts-1)/s.counts;
        unsigned j=n++;
        for(;j && rates[j-1]>rate;--j) rates[j]=rates[j-1];
        rates[j]=rate;
    }
    /* Prefer the fastest agreeing pair: a reference-side pause inflates a
       measured period. Keep its upper rate with a small rounding margin. */
    for(unsigned i=1;i<n;i++) {
        if(rates[i]-rates[i-1]>rates[i-1]/32) continue;
        timer->scale=rates[i]+rates[i]/1024+1;
        return 1;
    }
    return 0;
}
unsigned cp_timer_load(cp_timer timer,unsigned budget) {
    if(!timer.scale) return 0;
    const uint64_t reload=(uint64_t)budget*CP_CHARGE_UNIT/timer.scale;
    return reload>UINT32_MAX?UINT32_MAX:(unsigned)reload;
}
unsigned cp_timer_charge(cp_timer timer,unsigned counts,unsigned budget) {
    if(!timer.scale || counts>cp_timer_load(timer,budget)) return budget;
    const uint64_t q16=(uint64_t)counts*timer.scale;
    return (unsigned)((q16+CP_CHARGE_UNIT-1)/CP_CHARGE_UNIT);
}

static unsigned bits(unsigned x) {
    unsigned n=0;
    for(;x;x&=x-1) ++n;
    return n;
}
static unsigned bit_slot(unsigned x) {
    unsigned i=0;
    for(;!(x&1u);x>>=1) ++i;
    return i;
}
static int valid_id(unsigned id) { return id && id<CP_POOLS; }
static unsigned maximum(unsigned a,unsigned b) { return a>b?a:b; }
static unsigned quota_total(const cp_table *t,unsigned except) {
    unsigned total=0;
    for(unsigned i=1;i<CP_POOLS;i++) if(i!=except && t->pools[i].kind==CP_QUOTA)
        total+=maximum(t->pools[i].quota,t->pools[i].next_quota);
    return total;
}
int cp_set_shared(cp_table *t,unsigned mask) {
    if((mask&~t->usable) || quota_total(t,0)>bits(mask)*CP_MILLI) return 0;
    for(unsigned i=1;i<CP_POOLS;i++) if(t->pools[i].kind==CP_DEDICATED && (t->pools[i].mask&mask))
        return 0;
    t->shared=mask;
    return 1;
}
int cp_set_dedicated(cp_table *t,unsigned id,unsigned mask,unsigned flags) {
    if(!valid_id(id) || !mask || (mask&(~t->usable|t->shared)) ||
       (flags&~(CP_LEND|CP_BORROW|CP_ISOLATED)) ||
       ((flags&CP_ISOLATED) && (flags&(CP_LEND|CP_BORROW))) ||
       t->pools[id].kind==CP_QUOTA) return 0;
    for(unsigned i=1;i<CP_POOLS;i++) if(i!=id && t->pools[i].kind==CP_DEDICATED && (t->pools[i].mask&mask))
        return 0;
    t->pools[id]=(cp_pool){.kind=CP_DEDICATED,.mask=mask,.flags=flags};
    return 1;
}
static void advance(cp_pool *p,uint64_t epoch) {
    if(p->epoch==epoch) return;
    if(p->epoch>epoch) return;
    p->quota=p->next_quota;
    p->epoch=epoch;
    p->reserved=0;
}
int cp_set_quota(cp_table *t,unsigned id,unsigned quota,unsigned flags,uint64_t now) {
    if(!valid_id(id) || !quota || (flags&~CP_BORROW) || t->pools[id].kind==CP_DEDICATED) return 0;
    cp_pool p=t->pools[id];
    const unsigned capacity=bits(t->shared)*CP_MILLI;
    const int nonincreasing=p.kind==CP_QUOTA && quota<=p.next_quota;
    const uint64_t epoch=now/CP_PERIOD_NS;
    if(!p.kind) p=(cp_pool){.kind=CP_QUOTA,.quota=quota,.next_quota=quota,.epoch=epoch};
    else advance(&p,epoch);
    if(!nonincreasing &&
       (quota>capacity || quota_total(t,id)+maximum(p.quota,quota)>capacity)) return 0;
    p.next_quota=quota;
    p.flags=flags;
    t->pools[id]=p;
    return 1;
}
int cp_drop(cp_table *t,unsigned id) {
    if(!valid_id(id) || !t->pools[id].kind) return 0;
    t->pools[id]=(cp_pool){0};
    return 1;
}
unsigned cp_owner(const cp_table *t,unsigned slot) {
    if(slot>=sizeof(unsigned)*8) return 0;
    for(unsigned i=1;i<CP_POOLS;i++) if(t->pools[i].kind==CP_DEDICATED && (t->pools[i].mask&(1u<<slot))) return i;
    return 0;
}
int cp_has_guarantee(cp_table *t,unsigned runnable,uint64_t now) {
    const uint64_t epoch=now/CP_PERIOD_NS;
    if((CP_PERIOD_NS-now%CP_PERIOD_NS)/CP_TICK_NS<1000) return 0;
    for(unsigned i=1;i<CP_POOLS;i++) if(runnable&(1u<<i)) {
        cp_pool *p=&t->pools[i];
        if(p->kind!=CP_QUOTA) continue;
        advance(p,epoch);
        const unsigned cap=p->quota*(CP_PERIOD_TICKS/CP_MILLI);
        if(p->reserved<cap && cap-p->reserved>=1000) return 1;
    }
    return 0;
}
int cp_offer(cp_table *t,unsigned id,unsigned idle,unsigned runnable,uint64_t now,int loans,cp_slice *slice) {
    if(!valid_id(id) || !slice || !t->pools[id].kind) return 0;
    cp_pool *p=&t->pools[id];
    const uint64_t epoch=now/CP_PERIOD_NS;
    unsigned mask=0,ticks=CP_SLICE_TICKS,borrowed=0;
    idle&=t->usable;
    if(p->kind==CP_DEDICATED) mask=idle&p->mask;
    else {
        advance(p,epoch);
        const unsigned cap=p->quota*(CP_PERIOD_TICKS/CP_MILLI);
        const unsigned before_boundary=(unsigned)((CP_PERIOD_NS-now%CP_PERIOD_NS)/CP_TICK_NS);
        if(p->epoch==epoch && p->reserved<cap) {
            if(ticks>cap-p->reserved) ticks=cap-p->reserved;
            if(ticks>before_boundary) ticks=before_boundary;
            if(ticks>=1000) mask=idle&t->shared;
        }
    }
    if(!mask && loans && (p->flags&CP_BORROW) && !(p->flags&CP_ISOLATED)) {
        unsigned assigned=t->shared;
        const int guaranteed=cp_has_guarantee(t,runnable,now);
        for(unsigned j=1;j<CP_POOLS;j++) {
            cp_pool *other=&t->pools[j];
            if(other->kind==CP_DEDICATED) {
                assigned|=other->mask;
                if(j!=id && (other->flags&CP_LEND) && !(runnable&(1u<<j))) mask|=other->mask;
            }
        }
        mask|=t->usable&~assigned;
        if(!guaranteed) mask|=t->shared;
        mask&=idle;
        borrowed=1;
        ticks=CP_SLICE_TICKS;
    }
    if(!mask) return 0;
    if(p->kind==CP_QUOTA && !borrowed) p->reserved+=ticks;
    *slice=(cp_slice){id,bit_slot(mask),ticks,borrowed,p->kind==CP_QUOTA,epoch};
    return 1;
}
void cp_return(cp_table *t,const cp_slice *slice,unsigned used,uint64_t now) {
    if(!valid_id(slice->id) || slice->borrowed || used>slice->ticks) return;
    cp_pool *p=&t->pools[slice->id];
    if(p->kind==CP_QUOTA) {
        advance(p,now/CP_PERIOD_NS);
        if(p->epoch==slice->epoch && p->reserved>=slice->ticks) p->reserved-=slice->ticks-used;
    }
}
