#include "core_pool.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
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
    puts("Core pools: reserve, separation, quotas, live resize, isolated and owner-lending policy PASS");
    return 0;
}
