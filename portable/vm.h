#ifndef EIDOLON_PORTABLE_VM_H
#define EIDOLON_PORTABLE_VM_H
#include <stdint.h>
enum { EID_PORT_OK, EID_PORT_FORMAT, EID_PORT_CAP, EID_PORT_IO };
enum { EID_PORT_CONSOLE = 1 };
struct eid_port {
    unsigned capabilities;
    int (*character)(unsigned char);
    uint32_t (*multiply)(uint32_t, uint32_t);
};
int eid_port_execute(const uint8_t *, unsigned, const struct eid_port *);
int eid_port_run_demo(const struct eid_port *);
#endif
