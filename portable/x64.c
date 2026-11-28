#include "vm.h"
#include "serial.h"

static int character(unsigned char c) {
    return serial_put_checked(c);
}

void eid_port_x64(void) {
    const struct eid_port host = { EID_PORT_CONSOLE, character, 0 };
    serial_write("EIDOLON_PORTABLE_BEGIN\n");
    const int rc = eid_port_run_demo(&host);
    serial_write(rc == EID_PORT_OK ? "EIDOLON_PORTABLE_OK\n" : "EIDOLON_PORTABLE_FAIL\n");
}
