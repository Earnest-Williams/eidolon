#ifndef EIDOLON_HPET_H
#define EIDOLON_HPET_H
#include <stdint.h>

/* HPET (F1): the main counter, and timer 0 as a one-shot interrupt routed
 * through the I/O APIC. Legacy replacement routing is left off. */
typedef struct {
    volatile uint64_t *base;
    uint32_t period_fs;      /* counter tick, femtoseconds */
    unsigned timers, wide;   /* timer count; 64-bit main counter */
    uint32_t route_caps;     /* timer 0's allowed I/O APIC inputs */
    unsigned route;          /* chosen input, or 32 */
} hpet_state;
/* Validate the capabilities (a period of 1 to 100 ns, at least one timer,
   a nonzero revision) and start the main counter. 0 when unusable. */
int hpet_init(hpet_state *,uintptr_t base);
uint64_t hpet_counter(const hpet_state *);
/* Highest supported, unclaimed input in the active I/O APIC's range.
   Return 32 when none can be routed. Pure. */
unsigned hpet_pick_route(uint32_t caps,uint32_t avoid,uint32_t first,uint32_t count);
/* Timer 0: one interrupt after ns nanoseconds (edge, on the chosen route),
   or stop it. */
void hpet_arm(hpet_state *,uint64_t ns);
void hpet_disarm(hpet_state *);
/* Counter ticks for ns nanoseconds, at least 1. Pure. */
uint64_t hpet_ticks(uint32_t period_fs,uint64_t ns);
#endif
