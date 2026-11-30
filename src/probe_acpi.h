#ifndef EIDOLON_PROBE_ACPI_H
#define EIDOLON_PROBE_ACPI_H
#include "efi.h"
int probe_8042_advertised(const efi_system_table *);
/* The FADT's RTC CMOS century index (offset 108): 0 when the platform says
   its RTC has no century register, -1 when no single valid FADT is found.
   Must run before ExitBootServices, while the UEFI configuration table is
   still the firmware's. */
int acpi_rtc_century(const efi_system_table *);
#endif
