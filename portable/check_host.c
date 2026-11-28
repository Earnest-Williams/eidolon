#include "vm.h"
#include <assert.h>
#include <string.h>

static char out[16];
static unsigned used, multiplies;
static int writechar(unsigned char c) {
    if (used == sizeof out) return 0;
    out[used++] = (char)c;
    return 1;
}
static uint32_t multiply(uint32_t a, uint32_t b) {
    ++multiplies;
    return a*b;
}
static int fail_write(unsigned char c) { (void)c; return 0; }

int main(void) {
    struct eid_port host = { EID_PORT_CONSOLE, writechar, multiply };
    assert(eid_port_run_demo(&host) == EID_PORT_OK);
    assert(used == 5 && multiplies == 1 && !memcmp(out,"02ca\n",5));
    used = multiplies = 0;
    host.capabilities = 0;
    assert(eid_port_run_demo(&host) == EID_PORT_CAP && !used && !multiplies);
    host.capabilities = EID_PORT_CONSOLE;
    /* Would have printed and multiplied before finding a bad trailer without preflight. */
    const uint8_t bad[] = {'E','I','D',1,1,9,1,2,0,1,1,0,3,4,42};
    assert(eid_port_execute(bad,sizeof bad,&host) == EID_PORT_FORMAT && !used && !multiplies);
    const uint8_t over[] = {'E','I','D',1,0,28,
        1,0,0, 1,0,0, 1,0,0, 1,0,0, 1,0,0, 1,0,0, 1,0,0, 1,0,0, 1,0,0, 255};
    assert(eid_port_execute(over,sizeof over,&host) == EID_PORT_FORMAT);
    host.character = fail_write;
    assert(eid_port_run_demo(&host) == EID_PORT_IO);
    return 0;
}
