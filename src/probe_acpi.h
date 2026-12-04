#ifndef EIDOLON_PROBE_ACPI_H
#define EIDOLON_PROBE_ACPI_H
#include "efi.h"
#include "handoff.h"
int probe_8042_advertised(const efi_system_table *);
/* The FADT's RTC CMOS century index (offset 108): 0 when the platform says
   its RTC has no century register, -1 when no single valid FADT is found.
   Must run before ExitBootServices, while the UEFI configuration table is
   still the firmware's. */
int acpi_rtc_century(const efi_system_table *);
/* Interrupt routing from the MADT, before ExitBootServices. Returns 1 and
   fills *out (status 1) on success; otherwise sets out->status to -1 when
   there is no MADT or 0 when it is malformed, and returns 0. */
int acpi_irq_routing(const efi_system_table *, eidolon_irq_routing *);
/* Capture one validated segment-zero MCFG allocation before EBS. Any
   absent, malformed or unsupported table clears out->base. */
int acpi_processor_boot(const efi_system_table *,eidolon_processor_boot *);
int acpi_pci_ecam(const efi_system_table *, eidolon_ecam *);
#endif
