/* Generated from bounded loopback observations, not from a register map. */
#include "driver_lab.h"

const char *lab_recipe_id(void) { return "7b081fab10f2324e921ca155911c2ce3614df0abeda9f6a5830ba3ccbc9daa8f"; }

int lab_roundtrip(volatile uint32_t *regs, uint32_t input, uint32_t *output) {
    if (!lab_wait(regs + 5, 86)) return 0;
    regs[6] = input;
    regs[1] = 3;
    if (!lab_wait(regs + 5, 234)) return 0;
    *output = regs[2];
    regs[1] = 4;
    return lab_wait(regs + 5, 86);
}
