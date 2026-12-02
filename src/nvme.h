#ifndef EIDOLON_NVME_H
#define EIDOLON_NVME_H
#include "pci.h"
struct trial_options;
void nvme_fixture(const pci_function *,const struct trial_options *);
#if defined(EIDOLON_NATIVE_FS) && (defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER))
#include "efs.h"
/* Resident-only, outside an active block operation. Non-NVMe devices are
 * unaffected. A controller reset is not a filesystem durability fence. */
int nvme_volume_needs_recovery(const efs_device *);
int nvme_volume_recover(const efs_device *);
#endif
#if defined(EIDOLON_GUEST_NATIVE) && defined(EIDOLON_NATIVE_FS) && !defined(EIDOLON_BOOTFS)
#include "efs.h"
/* Completion interrupts (MSI-X entry 0, vector 67). nvme_idle, set by the
   kernel, sleeps until an interrupt or a short timer; while interrupts are
   on, filesystem commands wait in it instead of spinning. */
extern void (*nvme_idle)(void);
int nvme_irq_set(int on);
typedef struct {
    unsigned msix, irq, crash_queue, crash_resets;
    uint64_t irq_waits, irq_completions, polled_completions;
} nvme_stats;
int nvme_status(nvme_stats *);
/* A device for the crash path: the volume's blocks through queue pair 2,
   which nothing else uses, resetting the controller onto private queues if
   it is not ready. */
int nvme_crash_device(const efs_device *volume,efs_device *out);
/* Allow the crash device's controller reset: call once the kernel is
   past saving (the fatal path). Before it, a failed crash command just
   fails. */
void nvme_crash_fatal(void);
/* Test only: arm a fault for an in-flight command on the live writable
   NVMe volume; mode 2 also disables the controller first. Mode 0 disarms. */
int nvme_fault_arm(const efs_device *volume,unsigned mode);
#endif
#endif
