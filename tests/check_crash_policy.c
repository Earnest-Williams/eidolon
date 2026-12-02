/* Host checks for when a crash dump may be erased. */
#include "../src/crash_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    const crash_facts good={1,0,1,1,1,1};
    crash_facts f=good;
    assert(crash_assess(&f)==CRASH_IMPORTED && crash_clear(CRASH_IMPORTED));
    /* A refused import (storage fenced, full or failing) keeps the dump. */
    f.imported=0;
    assert(crash_assess(&f)==CRASH_IMPORT_REFUSED && !crash_clear(CRASH_IMPORT_REFUSED));
    /* Read errors keep it, whether on the header or the payload. */
    f=good; f.header_read=0;
    assert(crash_assess(&f)==CRASH_UNREADABLE && !crash_clear(CRASH_UNREADABLE));
    f=good; f.payload_read=0; f.imported=0;
    assert(crash_assess(&f)==CRASH_UNREADABLE);
    /* Proven corruption is cleared; a blank area is left alone. */
    f=good; f.header_valid=0;
    assert(crash_assess(&f)==CRASH_CORRUPT && crash_clear(CRASH_CORRUPT));
    f=good; f.payload_valid=0; f.imported=0;
    assert(crash_assess(&f)==CRASH_CORRUPT);
    f=good; f.header_blank=1;
    assert(crash_assess(&f)==CRASH_EMPTY && !crash_clear(CRASH_EMPTY));
    /* Every combination: erasing implies imported or proven corrupt. */
    for(unsigned m=0;m<64;m++) {
        const crash_facts x={m&1,(m>>1)&1,(m>>2)&1,(m>>3)&1,(m>>4)&1,(m>>5)&1};
        const enum crash_state s=crash_assess(&x);
        if(crash_clear(s))
            assert((x.header_read && !x.header_blank &&
                    (!x.header_valid || (x.payload_read && (!x.payload_valid || x.imported)))));
        assert(strlen(crash_state_name(s))>0);
    }
    puts("Crash policy: dumps are erased only after import or proven corruption PASS");
    return 0;
}
