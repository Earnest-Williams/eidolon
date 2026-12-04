#ifndef EIDOLON_AP_PROBE_H
#define EIDOLON_AP_PROBE_H
#include "handoff.h"
void ap_probe_run(const eidolon_handoff *);
#ifdef EIDOLON_AP_EXEC
typedef void (*ap_resident_work)(void *);
unsigned ap_resident_count(void);
unsigned ap_pool_mask(void);
int ap_resident_submit(unsigned,ap_resident_work,void *);
int ap_resident_done(unsigned);
int ap_resident_take(unsigned);
int ap_resident_interrupt(unsigned);
void ap_work_wake(void);
#endif
#endif
