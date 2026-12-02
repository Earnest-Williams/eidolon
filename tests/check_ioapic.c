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
    puts("check_ioapic: redirection entries and flag decoding PASS");
    return 0;
}
