#include "core_pool.h"
#include <assert.h>
#include <stdio.h>
static void timers(void) {
    const cp_timer_sample quick[]={{1200000,240000},{1000000,200000},{2000000,150000}};
    const cp_timer_sample slow[]={{1600000,40000},{2000000,50000},{0,0}};
    const cp_timer_sample bad[]={{1000000,0},{1000000,10000},{3000000,10000},{21000000,40000}};
    const cp_timer_sample paused[]={{15000000,75000},{1000000,50000},{1600000,80000}};
    cp_timer fast,other,broken;
    assert(cp_timer_calibrate(&fast,quick,3));
    assert(cp_timer_calibrate(&other,slow,3));
    assert(!cp_timer_calibrate(&broken,bad,4) && !cp_timer_load(broken,CP_SLICE_TICKS));
    assert(!cp_timer_calibrate(&broken,quick,1));
    assert(cp_timer_calibrate(&broken,paused,3));
    assert(cp_timer_load(broken,CP_SLICE_TICKS)>99000);
    assert(cp_timer_load(fast,250)*5u<=250u*CP_TICK_NS);
    assert(cp_timer_load(other,250)*40u<=250u*CP_TICK_NS);
    assert(cp_timer_load(other,1)==0);
    assert(cp_timer_charge(fast,0,CP_SLICE_TICKS)==0);
    assert(cp_timer_charge(other,UINT32_MAX,250)==250);
    assert(cp_timer_charge(fast,200,CP_SLICE_TICKS)==63);
    assert(cp_timer_charge(other,25,CP_SLICE_TICKS)==63);

    cp_table t={.usable=6,.shared=6};
    cp_slice a,b;
    assert(cp_set_quota(&t,1,1000,0,0));
    assert(cp_offer(&t,1,2,0,0,0,&a) && cp_offer(&t,1,4,0,0,0,&b));
    cp_return(&t,&a,cp_timer_charge(fast,200,a.ticks),0);
    cp_return(&t,&b,cp_timer_charge(other,25,b.ticks),0);
    assert(t.pools[1].reserved==126);
}
static void degraded(void) {
    cp_table t={.usable=6,.shared=6};
    cp_slice s;
    assert(cp_set_quota(&t,1,1100,0,0) && cp_set_quota(&t,2,900,0,0));
    t.usable=t.shared=2;
    assert(!cp_set_quota(&t,3,1,0,0) && !cp_set_quota(&t,2,901,0,0));
    assert(!cp_set_quota(&t,1,UINT32_MAX,0,0));
    assert(cp_set_quota(&t,1,1050,0,0));
    assert(!cp_set_quota(&t,1,1051,0,0));
    assert(cp_set_quota(&t,1,700,0,0) && cp_set_quota(&t,2,300,0,0));
    assert(t.pools[1].quota==1100 && t.pools[2].quota==900);
    assert(!cp_set_quota(&t,3,1,0,CP_PERIOD_NS-1));
    assert(cp_offer(&t,1,2,0,CP_PERIOD_NS,0,&s) && t.pools[1].quota==700);
    assert(cp_offer(&t,2,2,0,CP_PERIOD_NS,0,&s) && t.pools[2].quota==300);
    assert(!cp_set_quota(&t,3,1,0,CP_PERIOD_NS));
    assert(cp_set_quota(&t,2,250,0,CP_PERIOD_NS));
    assert(!cp_set_quota(&t,3,50,0,CP_PERIOD_NS));
    assert(cp_offer(&t,2,2,0,CP_PERIOD_NS*2,0,&s) && t.pools[2].quota==250);
    assert(cp_set_quota(&t,3,50,0,CP_PERIOD_NS*2));
}
int main(void) {
    timers();
    degraded();
    cp_table t={.usable=0x1e};
    cp_slice s;
    assert(!cp_set_dedicated(&t,1,1,0));
    assert(!cp_set_dedicated(&t,1,2,CP_ISOLATED|CP_BORROW));
    assert(cp_set_dedicated(&t,1,2,CP_ISOLATED));
    assert(cp_set_dedicated(&t,2,4,CP_LEND|CP_BORROW));
    assert(!cp_set_shared(&t,6) && cp_set_shared(&t,8));
    assert(cp_set_quota(&t,3,750,CP_BORROW,0));
    assert(!cp_set_quota(&t,4,251,0,0) && cp_set_quota(&t,4,250,0,0));
    assert(!cp_set_shared(&t,0));
    assert(!cp_offer(&t,1,0x1c,0,0,1,&s));
    assert(cp_offer(&t,1,2,0,0,1,&s) && s.slot==1 && !s.borrowed);
    assert(cp_offer(&t,3,4,0,0,1,&s) && s.slot==2 && s.borrowed);
    assert(!cp_offer(&t,3,4,1u<<2,0,1,&s));
    assert(cp_offer(&t,3,0x10,0,0,1,&s) && s.slot==4 && s.borrowed);
    assert(!cp_offer(&t,3,2,0,0,1,&s));
    unsigned sum=0;
    while(cp_offer(&t,3,8,1u<<4,0,0,&s)) {
        assert(s.slot==3 && !s.borrowed && s.ticks<=CP_SLICE_TICKS);
        sum+=s.ticks;
    }
    assert(sum==750*(CP_PERIOD_TICKS/CP_MILLI));
    assert(cp_set_quota(&t,3,500,0,1));
    assert(!cp_offer(&t,3,8,0,1,0,&s));
    assert(cp_offer(&t,3,8,0,CP_PERIOD_NS,0,&s) && t.pools[3].quota==500);
    cp_return(&t,&s,20,CP_PERIOD_NS);
    assert(t.pools[3].reserved==20);
    assert(cp_set_dedicated(&t,2,0x10,CP_LEND));
    assert(!cp_offer(&t,2,4,0,CP_PERIOD_NS,0,&s));
    assert(cp_offer(&t,2,0x10,0,CP_PERIOD_NS,0,&s) && s.slot==4);
    assert(cp_owner(&t,1)==1 && cp_owner(&t,4)==2 && !cp_owner(&t,0));
    assert(cp_drop(&t,4) && !cp_drop(&t,4));
    puts("Core pools: timer normalization, reserve, separation, quotas, live resize, isolated and owner-lending policy PASS");
    return 0;
}
