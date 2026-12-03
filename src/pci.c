#include "pci.h"
#include "x86_io.h"

enum { PCI_ADDRESS = 0xcf8, PCI_DATA = 0xcfc };

/* Q35, segment 0, first 256 config bytes; one CPU, interrupts off. */
static uint32_t select_register(pci_address address, uint8_t offset) {
    return UINT32_C(0x80000000) |
                        ((uint32_t)address.bus << 16) |
                        ((uint32_t)address.slot << 11) |
                        ((uint32_t)address.function << 8) |
                        (offset & 0xfcu);
}

uint32_t q35_pci_read32(pci_address address, uint8_t offset) {
    x86_out32(PCI_ADDRESS, select_register(address, offset));
    return x86_in32(PCI_DATA);
}

/* Only the device owner may change the PCI command register.
 * Write 16 bits so PCI status W1C bits in the upper half are untouched. */
void q35_pci_write_command(pci_address address, uint16_t command) {
    x86_out32(PCI_ADDRESS, select_register(address, 0x04));
    x86_out16(PCI_DATA, command);
}

/* A 16-bit configuration write, for capability registers such as MSI-X
 * message control. Never use it on the command/status register. */
void q35_pci_write16(pci_address address, uint8_t offset, uint16_t value) {
    x86_out32(PCI_ADDRESS, select_register(address, offset));
    x86_out16((uint16_t)(PCI_DATA + (offset & 2u)), value);
}

/* Full-width BAR configuration, with device decoding disabled by caller. */
void q35_pci_write32(pci_address address, uint8_t offset, uint32_t value) {
    x86_out32(PCI_ADDRESS, select_register(address, offset));
    x86_out32(PCI_DATA, value);
}

void pci_enumerate(pci_read32_fn read32, pci_visit_fn visit, void *context) {
    uint8_t buses[256];
    uint64_t queued[4] = { 1, 0, 0, 0 };
    unsigned head = 0, tail = 1;
    buses[0] = 0;

    while (head < tail) {
        const uint8_t bus = buses[head++];
        for (unsigned slot = 0; slot < 32; ++slot) {
            unsigned functions = 1;
            for (unsigned function = 0; function < functions; ++function) {
                const pci_address address = { bus, (uint8_t)slot, (uint8_t)function };
                const uint32_t id = read32(address, 0x00);
                if ((uint16_t)id == 0xffffu) continue;

                const uint32_t class_revision = read32(address, 0x08);
                const uint8_t header = (uint8_t)(read32(address, 0x0c) >> 16);
                if (function == 0 && (header & 0x80u)) functions = 8;
                const pci_function found = {
                    .address = address, .vendor = (uint16_t)id, .device = (uint16_t)(id >> 16),
                    .revision = (uint8_t)class_revision,
                    .class_code = (uint8_t)(class_revision >> 24),
                    .subclass = (uint8_t)(class_revision >> 16),
                    .header_type = header & 0x7fu,
                };
                visit(&found, context);

                /* Follow firmware-assigned bridges; do not renumber buses. */
                if (found.header_type != 1 || found.class_code != 6 || found.subclass != 4)
                    continue;
                const uint32_t numbers = read32(address, 0x18);
                const uint8_t primary = (uint8_t)numbers;
                const uint8_t secondary = (uint8_t)(numbers >> 8);
                const uint8_t subordinate = (uint8_t)(numbers >> 16);
                if (primary != bus || secondary <= bus || secondary > subordinate) continue;
                const uint64_t bit = UINT64_C(1) << (secondary % 64u);
                if (queued[secondary / 64u] & bit) continue;
                queued[secondary / 64u] |= bit;
                buses[tail++] = secondary; /* At most all 256 distinct buses. */
            }
        }
    }
}
