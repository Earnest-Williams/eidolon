#ifndef EIDOLON_PCI_ECAM_H
#define EIDOLON_PCI_ECAM_H
#include "handoff.h"
#include "pci.h"

/* Firmware-independent bounds checks, also used in host tests. */
uint64_t pci_ecam_address(const eidolon_ecam *, pci_address, uint16_t);
int pci_ecam_usable(const eidolon_handoff *, uint32_t host_id, uint64_t pciexbar);
int pci_ecam_has_express(const pci_function *, pci_read32_fn);

/* Single-CPU x64 seed inventory, with interrupts disabled. Starting ECAM
   proves Q35's enabled hardware aperture matches MCFG and prepares a private
   UC window. Only one 4 KiB function can be mapped at a time; stop restores
   original page tables before any driver or userspace entry. */
int q35_pci_ecam_start(const eidolon_handoff *);
void q35_pci_ecam_stop(void);
/* Compatibility adapter for callers that only need conventional PCI offsets. */
uint32_t q35_pci_inventory_read32(pci_address, uint8_t);
/* Extended access only: no truncation or port fallback. Returns 0 and
   leaves *value unchanged when the access is not available or valid. */
int q35_pci_ecam_read32(pci_address, uint16_t offset, uint32_t *value);
#endif
