/* Host checks for I/O APIC redirection entries (register access is
   exercised on Q35). */
#include "../src/ioapic.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    /* Flags: bus default, explicit high/edge, low/level; reserved refused. */
    assert(ioapic_entry(0x41,0,3)==(0x41|(UINT64_C(3)<<56)));
    assert(ioapic_entry(0x41,0x5,0)==0x41);
    assert(ioapic_entry(0x41,0xf,1)==(0x41|(1u<<13)|(1u<<15)|(UINT64_C(1)<<56)));
    assert(ioapic_entry(0x41,0xd,0)==(0x41|(1u<<15)));
    assert(ioapic_entry(0x41,0x7,0)==(0x41|(1u<<13)));
    assert(ioapic_entry(0x41,0x2,0)==0 && ioapic_entry(0x41,0x8,0)==0);
    assert(ioapic_entry(0x10,0,0)==0);
    /* Bus default and explicit edge route; level (and reserved) stay polled. */
    assert(ioapic_isa_routable(0) && ioapic_isa_routable(0x5) && ioapic_isa_routable(0x7));
    assert(!ioapic_isa_routable(0xd) && !ioapic_isa_routable(0xf) && !ioapic_isa_routable(0x8));
    /* A fake register window: index at [0], data at [4]. Advertise 240
       entries; only the first 120 have redirection registers. */
    static volatile uint32_t window[8];
    window[4]=UINT32_C(0xef)<<16;
    assert(ioapic_entries(window)==240);
    assert(!ioapic_route(window,16,15,0x41) && !ioapic_route(window,16,16+120,0x41));
    assert(window[0]==1); /* refused before any redirection write */
    assert(ioapic_route(window,16,16+119,0x41) && window[0]==0x10+2*119 && window[4]==0x41);
    puts("check_ioapic: redirection entries, flag decoding and route bounds PASS");
    return 0;
}
