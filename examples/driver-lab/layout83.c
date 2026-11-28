/* Generated from bounded loopback observations, not from a register map. */
#include "driver_lab.h"

const char *lab_recipe_id(void) { return "7a7e86a24012e112b5c25cb947d5ec3c63e3ff0466bd32a44e55e84e2c850453"; }

int lab_roundtrip(volatile uint32_t *regs, uint32_t input, uint32_t *output) {
    if (!lab_wait(regs + 0, 28)) return 0;
    regs[7] = input;
    regs[3] = 4;
    if (!lab_wait(regs + 0, 70)) return 0;
    *output = regs[6];
    regs[3] = 1;
    return lab_wait(regs + 0, 28);
}
