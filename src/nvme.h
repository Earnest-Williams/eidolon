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
#endif
