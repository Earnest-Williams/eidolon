#include <stddef.h>
#include "cells.h"

enum {
    PCI_STATUS_CAP_LIST = 1u << 20, /* Status bit 4 in the command/status dword. */
    PCI_CAP_VENDOR = 0x09,
    VIRTIO_CAP_COMMON = 1, VIRTIO_CAP_NOTIFY = 2,
    VIRTIO_CAP_ISR = 3, VIRTIO_CAP_DEVICE = 4,
    BLOCK_CAPS = 0x1e,
};

static const pci_cell modern_block_probe = {
    .id = VIRTIO_BLK_MODERN_ID,
    .vendor = 0x1af4, .device = 0x1042, .capabilities = BLOCK_CAPS,
    .requirement = CELL_REQUIRE_VIRTIO_BLK_MODERN,
};

/* Check the four expected VirtIO capability descriptors without mapping or
 * touching device registers, including the side-effecting ISR register. */
static uint8_t virtio_capabilities(pci_address address, pci_read32_fn read32,
                                   virtio_pci_layout *layout) {
    if (!(read32(address, 0x04) & PCI_STATUS_CAP_LIST)) return 0;
    uint8_t offset = (uint8_t)read32(address, 0x34);
    uint64_t visited = 0; /* 48 aligned offsets in 0x40..0xfc. */
    uint8_t seen = 0;

    while (offset) {
        if (offset < 0x40u || (offset & 3u)) return 0;
        const uint64_t bit = UINT64_C(1) << ((offset - 0x40u) / 4u);
        if (visited & bit) return 0;
        visited |= bit;

        const uint32_t cap = read32(address, offset);
        const uint8_t length = (uint8_t)(cap >> 16);
        const uint8_t type = (uint8_t)(cap >> 24);
        if ((uint8_t)cap == PCI_CAP_VENDOR && type >= VIRTIO_CAP_COMMON &&
            type <= VIRTIO_CAP_DEVICE && length >= (type == VIRTIO_CAP_NOTIFY ? 20u : 16u) &&
            (unsigned)offset + length <= 256u) {
            const uint8_t bar = (uint8_t)read32(address, (uint8_t)(offset + 4u));
            const uint32_t region_offset = read32(address, (uint8_t)(offset + 8u));
            const uint32_t region_length = read32(address, (uint8_t)(offset + 12u));
            const unsigned min_length = type == VIRTIO_CAP_COMMON ? 56u :
                type == VIRTIO_CAP_DEVICE ? 8u : type == VIRTIO_CAP_NOTIFY ? 2u : 1u;
            const unsigned alignment = type == VIRTIO_CAP_ISR ? 1u :
                type == VIRTIO_CAP_NOTIFY ? 2u : 4u;
            if (bar < 6u && region_length >= min_length &&
                !(region_offset & (alignment - 1u)) && !(seen & (1u << type))) {
                seen |= (uint8_t)(1u << type);
                if (layout) {
                    const virtio_pci_region region = { region_offset, region_length, bar };
                    if (type == VIRTIO_CAP_COMMON) layout->common = region;
                    if (type == VIRTIO_CAP_DEVICE) layout->device = region;
                    if (type == VIRTIO_CAP_NOTIFY) {
                        layout->notify = region;
                        layout->notify_multiplier = read32(address, (uint8_t)(offset + 16u));
                    }
                }
            }
        }
        offset = (uint8_t)(cap >> 8);
    }

    return seen;
}

int virtio_block_pci_layout(const pci_function *function, pci_read32_fn read32,
                            virtio_pci_layout *layout) {
    if (function->vendor != modern_block_probe.vendor ||
        function->device != modern_block_probe.device || function->header_type != 0)
        return 0;
    return virtio_capabilities(function->address, read32, layout) == modern_block_probe.capabilities;
}

const pci_cell *select_pci_cell(const pci_function *function, pci_read32_fn read32) {
    /* A bus address or revision is not part of this cell's compatibility. */
    return virtio_block_pci_layout(function, read32, NULL) ? &modern_block_probe : NULL;
}
