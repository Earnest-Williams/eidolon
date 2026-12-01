/* Host checks for HPET route choice and tick arithmetic; register access
   is exercised on Q35. */
#include "../src/hpet.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    /* QEMU's Q35 timer 0 allows inputs 2, 8 and 16-23. */
    assert(hpet_pick_route(0x00ff0104u,0,0,32)==23);
    assert(hpet_pick_route(0x00ff0104u,0x00f00000u,0,32)==19);
    assert(hpet_pick_route(0x00000104u,0,0,32)==8);
    assert(hpet_pick_route(0x00000104u,0x100u,0,32)==2);
    assert(hpet_pick_route(0x4u,0x4u,0,32)==32 && hpet_pick_route(0,0,0,32)==32);
    /* Skip out-of-range candidates, and do not claim a routed PCI line. */
    assert(hpet_pick_route(0x00ff0104u,0,0,16)==8);
    assert(hpet_pick_route(0x00ff0104u,0,9,7)==32);
    assert(hpet_pick_route(0x00ff0104u,0x00ff0104u,0,24)==32);
    assert(hpet_pick_route(0x80000000u,0,31,1)==31);
    /* 10 MHz (100 ns): 30 ms is 300000 ticks; sub-tick waits are 1 tick. */
    assert(hpet_ticks(100000000u,30000000u)==300000u);
    assert(hpet_ticks(69841279u,1000000000u)==14318179u);
    assert(hpet_ticks(100000000u,1)==1 && hpet_ticks(0,5)==1);
    assert(hpet_ticks(1u,UINT64_C(100000000000))==UINT64_MAX);
    puts("check_hpet: route choice and tick arithmetic PASS");
    return 0;
}
