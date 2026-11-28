#ifndef EIDOLON_CPU_H
#define EIDOLON_CPU_H

#include <stdbool.h>
#include <stdint.h>

void cpu_report(void);
void cpu_tuning_identity(void);

typedef struct {
    uint64_t cr4_before, xcr0_before, enabled;
    bool changed_cr4, saved_xcr0;
} cpu_vector_state;
/* Only in single-core fixture images whose entry disabled interrupts. */
bool cpu_vector_begin(cpu_vector_state *state, bool permit, const char **reason);
bool cpu_vector_end(const cpu_vector_state *state);
bool cpu_has_avx2_state_support(void);

/* Single-core post-EBS fixture; does not publish an application or scheduler ABI. */
bool cpu_dispatch_probe(bool permit_enable, bool *used_avx2);
bool cpu_dispatch_test(bool permit_enable);
#endif
