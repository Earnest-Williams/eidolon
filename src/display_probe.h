#ifndef EIDOLON_DISPLAY_PROBE_H
#define EIDOLON_DISPLAY_PROBE_H
#include "efi.h"
#include "handoff.h"

void eidolon_capture_display(eidolon_display *out, efi_system_table *st);
int eidolon_display_probe(const eidolon_handoff *h);

#endif
