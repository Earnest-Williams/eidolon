#ifndef EIDOLON_CELLS_H
#define EIDOLON_CELLS_H
#include "pci.h"

#define VIRTIO_BLK_MODERN_ID "virtio-blk-pci-modern-probe-v1"
enum { CELL_REQUIRE_VIRTIO_BLK_MODERN = 1u << 0 };

/* Built-in, fixed reference probe, not a generated or cache-loaded artifact. */
typedef struct {
    const char *id;
    uint16_t vendor, device;
    uint8_t capabilities;
    unsigned requirement;
} pci_cell;

typedef struct {
    uint32_t offset, length;
    uint8_t bar;
} virtio_pci_region;

typedef struct {
    virtio_pci_region common, notify, device;
    uint32_t notify_multiplier;
} virtio_pci_layout;

int virtio_block_pci_layout(const pci_function *function, pci_read32_fn read32,
                            virtio_pci_layout *layout);
const pci_cell *select_pci_cell(const pci_function *function, pci_read32_fn read32);
#endif
