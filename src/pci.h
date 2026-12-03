#ifndef EIDOLON_PCI_H
#define EIDOLON_PCI_H
#include <stdint.h>

typedef struct {
    uint8_t bus, slot, function;
} pci_address;

typedef struct {
    pci_address address;
    uint16_t vendor, device;
    uint8_t revision, class_code, subclass, header_type;
} pci_function;

typedef uint32_t (*pci_read32_fn)(pci_address, uint8_t);
typedef void (*pci_visit_fn)(const pci_function *, void *);

uint32_t q35_pci_read32(pci_address address, uint8_t offset);
void q35_pci_write_command(pci_address address, uint16_t command);
void q35_pci_write32(pci_address address, uint8_t offset, uint32_t value);
void q35_pci_write16(pci_address address, uint8_t offset, uint16_t value);
void pci_enumerate(pci_read32_fn read32, pci_visit_fn visit, void *context);
#endif
