#include "driver_lab.h"
#include "pci.h"
#include "serial.h"

enum { TRANSPORT_SLOT = 8, MEMORY_ENABLE = 2, MEMORY_BAR2 = 0x18 };

int lab_wait(const volatile uint32_t *word, uint32_t expected) {
    for (unsigned i = 0; i < 1500000; ++i) {
        if (*word == expected) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

void driver_lab_run(void) {
    const pci_address endpoint = {0, TRANSPORT_SLOT, 0};
    if (q35_pci_read32(endpoint, 0) != UINT32_C(0x11101af4)) {
        serial_write("EIDOLON_DRIVER_LAB_NO_DEVICE\n");
        return;
    }
    const uint32_t low = q35_pci_read32(endpoint, MEMORY_BAR2);
    if ((low & 7u) != 4u) {
        serial_write("EIDOLON_DRIVER_LAB_BAD_BAR\n");
        return;
    }
    const uintptr_t base = ((uint64_t)q35_pci_read32(endpoint, MEMORY_BAR2 + 4) << 32) | (low & ~15u);
    if (base < UINT64_C(0x80000000) || (base & 4095u) ||
        !(q35_pci_read32(endpoint, 4) & MEMORY_ENABLE)) {
        serial_write("EIDOLON_DRIVER_LAB_BAD_BAR\n");
        return;
    }
    static const uint32_t challenges[] = {0, UINT32_MAX, 0x80764ac2u, 0x134bd829u, 0xe0ac6183u};
    serial_write("EIDOLON_DRIVER_LAB_RECIPE ");
    serial_write(lab_recipe_id());
    serial_write("\n");
    volatile uint32_t *const regs = (volatile uint32_t *)base;
    for (unsigned i = 0; i < sizeof(challenges) / sizeof(challenges[0]); ++i) {
        uint32_t value = UINT32_C(0xa533709d);
        if (!lab_roundtrip(regs, challenges[i], &value)) {
            serial_write("EIDOLON_DRIVER_LAB_TIMEOUT\n");
            return;
        }
        if (value != challenges[i]) {
            serial_write("EIDOLON_DRIVER_LAB_WRONG_VALUE\n");
            return;
        }
        serial_write("EIDOLON_DRIVER_LAB_ECHO ");
        serial_hex_width(value, 8);
        serial_write("\n");
    }
    serial_write("EIDOLON_DRIVER_LAB_PASS\n");
}
