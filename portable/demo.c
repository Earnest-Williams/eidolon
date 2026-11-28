#include "vm.h"
#include "capsule.h"

int eid_port_run_demo(const struct eid_port *host) {
    return eid_port_execute(capsule, sizeof(capsule), host);
}
