#ifndef EIDOLON_DRIVER_LAB_H
#define EIDOLON_DRIVER_LAB_H
#include <stdint.h>
void driver_lab_run(void);
int lab_wait(const volatile uint32_t *word, uint32_t expected);
int lab_roundtrip(volatile uint32_t *regs, uint32_t input, uint32_t *output);
const char *lab_recipe_id(void);
#endif
