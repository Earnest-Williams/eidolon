#include "hpet.h"

enum { CAPS=0, CONFIG=2, COUNTER=30, T0_CONFIG=32, T0_COMPARATOR=33 };

uint64_t hpet_ticks(uint32_t period_fs,uint64_t ns) {
    if(!period_fs) return 1;
    /* ns * 10^6 fs/ns / period, without overflow for ns below ~18 s. */
    const uint64_t ticks=ns>UINT64_C(18000000000)?UINT64_MAX/period_fs:ns*UINT64_C(1000000)/period_fs;
    return ticks?ticks:1;
}

unsigned hpet_pick_route(uint32_t caps,uint32_t avoid) {
    const uint32_t allowed=caps&~avoid;
    for(unsigned i=32;i-->16;) if(allowed&(UINT32_C(1)<<i)) return i;
    for(unsigned i=16;i-->0;) if(allowed&(UINT32_C(1)<<i)) return i;
    return 32;
}

int hpet_init(hpet_state *h,uintptr_t base) {
    h->base=(volatile uint64_t *)base;
    const uint64_t caps=h->base[CAPS];
    h->period_fs=(uint32_t)(caps>>32);
    h->timers=(unsigned)((caps>>8)&31)+1;
    h->wide=(unsigned)((caps>>13)&1);
    if(caps==UINT64_MAX || !(caps&0xff) || !h->period_fs || h->period_fs>UINT32_C(100000000))
        return 0;
    h->route_caps=(uint32_t)(h->base[T0_CONFIG]>>32);
    h->route=32;
    /* Stop timer 0, then run the counter with legacy routing off. */
    h->base[T0_CONFIG]=h->base[T0_CONFIG]&~(uint64_t)(4|8|(31u<<9));
    h->base[CONFIG]=(h->base[CONFIG]&~(uint64_t)2)|1;
    return 1;
}

uint64_t hpet_counter(const hpet_state *h) { return h->base[COUNTER]; }

void hpet_arm(hpet_state *h,uint64_t ns) {
    if(h->route>31) return;
    uint64_t config=h->base[T0_CONFIG];
    config&=~(uint64_t)(2|8|(31u<<9)|(1u<<8)); /* edge, one-shot, 64-bit */
    config|=4|((uint64_t)h->route<<9);
    h->base[T0_CONFIG]=config;
    h->base[T0_COMPARATOR]=hpet_counter(h)+hpet_ticks(h->period_fs,ns);
}

void hpet_disarm(hpet_state *h) { h->base[T0_CONFIG]=h->base[T0_CONFIG]&~(uint64_t)4; }
