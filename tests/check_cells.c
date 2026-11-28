#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cells.h"

static uint32_t config[64];
static unsigned calls;

static uint32_t read32(pci_address addr, uint8_t offset) {
    (void)addr;
    assert(!(offset & 3u));
    ++calls;
    return config[offset / 4u];
}

static void cap(unsigned offset, unsigned next, unsigned type, unsigned size) {
    const unsigned length = type == 2 ? 20 : 16;
    config[offset / 4] = (uint32_t)(0x09 | next << 8 | length << 16 | type << 24);
    config[(offset + 4) / 4] = 4;
    config[(offset + 8) / 4] = 0;
    config[(offset + 12) / 4] = size;
}

static void setup(void) {
    memset(config, 0, sizeof(config));
    calls = 0;
    config[0x04 / 4] = UINT32_C(1) << 20;
    config[0x34 / 4] = 0x40;
    cap(0x40, 0x50, 1, 56);
    cap(0x50, 0x64, 2, 2);
    cap(0x64, 0x74, 3, 1);
    cap(0x74, 0, 4, 8);
}

int main(void) {
    pci_function function = { .address = {0, 3, 0}, .vendor = 0x1af4, .device = 0x1042 };
    setup();
    const pci_cell *cell = select_pci_cell(&function, read32);
    assert(cell && strcmp(cell->id, "virtio-blk-pci-modern-probe-v1") == 0);
    function.address = (pci_address){ 1, 7, 5 };
    function.revision = 23;
    assert(select_pci_cell(&function, read32) == cell);

    function.device = 0x1044; /* Same vendor, different class of device. */
    calls = 0;
    assert(!select_pci_cell(&function, read32));
    assert(calls == 0);
    function.device = 0x1042;

    setup();
    cap(0x74, 0x40, 4, 8); /* Cycle after all required capabilities. */
    assert(!select_pci_cell(&function, read32));
    assert(calls <= 18);

    setup();
    cap(0x74, 0, 4, 7); /* Undersized device-specific config. */
    assert(!select_pci_cell(&function, read32));

    setup();
    config[0x34 / 4] = 0xe0;
    cap(0xe0, 0xf4, 1, 56);
    config[0xf4 / 4] = UINT32_C(0x02140009); /* Capability crosses the 256-byte boundary. */
    assert(!select_pci_cell(&function, read32));
    assert(calls <= 7);
    puts("host cell checks passed: matching, decoy, cyclic and malformed lists");
    return 0;
}
