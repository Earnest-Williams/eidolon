#include "handoff.h"
#ifdef EIDOLON_DISPLAY_PROBE
#include "display_probe.h"
#endif
#ifdef EIDOLON_FRAME_SEED
#include "../guest/frame_seed.h"
#endif
#include "serial.h"
#include "cells.h"
#include "compose.h"
#include "cpu.h"
#ifdef EIDOLON_PCI_ECAM
#include "pci_ecam.h"
#define PCI_INVENTORY_READ q35_pci_inventory_read32
#else
#define PCI_INVENTORY_READ q35_pci_read32
#endif
#ifdef EIDOLON_PORTABLE
void eid_port_x64(void);
#endif
#ifdef EIDOLON_TUNE_VARIANT
void tune_run(void);
#endif
#ifdef EIDOLON_DRIVER_LAB
#include "driver_lab.h"
#endif
#include "block.h"
#if defined(EIDOLON_OBJECT_BOOT) || defined(EIDOLON_NATIVE_FS)
#include "nvme.h"
#endif
#ifdef EIDOLON_TRIAL_SLOT
#include "trial_wire.h"
#endif

#ifndef EIDOLON_BLOCK_TEST_MODE
#define EIDOLON_BLOCK_TEST_MODE 0
#endif

static uint64_t read_le(const uint8_t *bytes, unsigned length) {
    uint64_t value = 0;
    for (unsigned i = 0; i < length; ++i)
        value |= (uint64_t)bytes[i] << (i * 8);
    return value;
}

typedef struct {
    unsigned functions, selected;
    compose_plan plan;
#ifdef EIDOLON_PCI_ECAM
    unsigned extended;
#endif
#if EIDOLON_BLOCK_TEST_MODE
    unsigned fixture_found,fixture_nvme;
    pci_function fixture;
#endif
} inventory;

static void serial_bdf(pci_address address) {
    serial_hex_width(address.bus, 2);
    serial_write(":");
    serial_hex_width(address.slot, 2);
    serial_write(".");
    serial_hex_width(address.function, 1);
}

#ifdef EIDOLON_PCI_ECAM
/* Do not interpret conventional-only devices' bytes beyond 0xff as
   PCIe headers. Walk only the conventional capabilities list first. */
static int pci_express(const pci_function *f) {
    if (f->header_type>1 || !(PCI_INVENTORY_READ(f->address,4)&(1u<<20))) return 0;
    unsigned at=PCI_INVENTORY_READ(f->address,0x34)&0xffu;
    uint64_t seen=0;
    while (at>=0x40 && !(at&3)) {
        const uint64_t bit=UINT64_C(1)<<(at/4);
        if (seen&bit) return 0;
        seen|=bit;
        const uint32_t cap=PCI_INVENTORY_READ(f->address,(uint8_t)at);
        if ((cap&0xffu)==0x10) return 1;
        at=(cap>>8)&0xffu;
    }
    return 0;
}
static void inspect_extended(const pci_function *f) {
    uint32_t header;
    if (!pci_express(f) || !q35_pci_ecam_read32(f->address,0x100,&header) ||
        !(header&0xffffu) || (header&0xffffu)==0xffffu || !(header&0x000f0000u)) return;
    serial_write("EIDOLON_PCIE_EXT bdf=");
    serial_bdf(f->address);
    serial_write(" offset=0100 cap=");
    serial_hex_width(header&0xffffu,4);
    serial_write(" version=");
    serial_hex_width((header>>16)&15,1);
    serial_write("\n");
}
#endif

static void inspect_function(const pci_function *function, void *context) {
    inventory *result = context;
    ++result->functions;
    serial_write("EIDOLON_PCI_FUNCTION bdf=");
    serial_bdf(function->address);
    serial_write(" vendor=");
    serial_hex_width(function->vendor, 4);
    serial_write(" device=");
    serial_hex_width(function->device, 4);
    serial_write(" revision=");
    serial_hex_width(function->revision, 2);
    serial_write(" class=");
    serial_hex_width(function->class_code, 2);
    serial_hex_width(function->subclass, 2);
    serial_write("\n");

#if defined(EIDOLON_OBJECT_BOOT) || defined(EIDOLON_NATIVE_FS)
    if (function->address.bus==0 && function->address.slot==6 && function->address.function==0 &&
        function->vendor==0x1b36 && function->device==0x0010 &&
        (q35_pci_read32(function->address,8)>>8)==0x010802) {
        result->fixture=*function; result->fixture_found=1; result->fixture_nvme=1;
    }
#endif
#ifdef EIDOLON_PCI_ECAM
    if (result->extended) inspect_extended(function);
#endif
    const pci_cell *cell = select_pci_cell(function, PCI_INVENTORY_READ);
    if (!cell) return;
    ++result->selected;
    compose_note(&result->plan, cell);
#if EIDOLON_BLOCK_TEST_MODE
    /* Only the explicit secondary test disk at 00:06.0 is eligible. */
    if (function->address.bus == 0 && function->address.slot == 6 &&
        function->address.function == 0) {
        result->fixture = *function;
        result->fixture_found = 1;
    }
#endif
    serial_write("EIDOLON_CELL_SELECTED bdf=");
    serial_bdf(function->address);
    serial_write(" cell=");
    serial_write(cell->id);
    serial_write(" caps=");
    serial_hex_width(cell->capabilities, 2);
    serial_write("\n");
}

int32_t eidolon_rtc_century = -1;
const eidolon_handoff *eidolon_boot_handoff;

_Noreturn void eidolon_kernel_main(const eidolon_handoff *handoff) {
    serial_init();
    eidolon_rtc_century = handoff->rtc_century;
    eidolon_boot_handoff = handoff;
    if (!handoff->memory_map || handoff->descriptor_version != 1) {
        serial_write("\nEIDOLON_HANDOFF_FAIL memory-map ABI\n");
        eidolon_park();
    }

    /* UEFI descriptor version 1, respecting the firmware's descriptor stride. */
    const uint8_t *map = handoff->memory_map;
    uint64_t conventional_pages = 0;
    for (size_t offset = 0; offset < handoff->map_bytes;
         offset += handoff->descriptor_bytes) {
        const uint8_t *descriptor = map + offset;
        if (read_le(descriptor, 4) == 7) { /* EfiConventionalMemory */
            uint64_t pages = read_le(descriptor + 24, 8);
            if (pages > UINT64_MAX - conventional_pages) {
                serial_write("\nEIDOLON_HANDOFF_FAIL memory-map overflow\n");
                eidolon_park();
            }
            conventional_pages += pages;
        }
    }

#ifdef EIDOLON_FRAME_SEED
    if(!frame_seed_init(handoff)) {
        serial_write("\nEIDOLON_FRAME_FAIL seed backing plan\n");
        eidolon_park();
    }
#endif
    serial_write("\nEIDOLON_KERNEL_OK post-exit-boot-services attempts=");
    serial_hex(handoff->exit_attempt);
    serial_write(" descriptors=");
    serial_hex(handoff->map_bytes / handoff->descriptor_bytes);
    serial_write(" conventional_pages=");
    serial_hex(conventional_pages);
    serial_write("\n");

#ifdef EIDOLON_DISPLAY_PROBE
    serial_write(eidolon_display_probe(handoff) ? "EIDOLON_DISPLAY_PATTERN post-EBS\n" :
                 "EIDOLON_DISPLAY_UNAVAILABLE no validated linear GOP\n");
#endif
#ifdef EIDOLON_TRIAL_SLOT
    if (handoff->trial && handoff->trial->magic == TW_OPTIONS_MAGIC && handoff->trial->attempt &&
        handoff->trial->watchdog_mode == TW_WATCHDOG_EARLY_HANG) {
        serial_write("EIDOLON_WATCHDOG_HANG build=");
        serial_hex_width(EIDOLON_TRIAL_SLOT + 1, 2);
        serial_write("\n");
        eidolon_park();
    }
#endif
#ifdef EIDOLON_PORTABLE
    eid_port_x64();
#endif
    cpu_report();
    cpu_tuning_identity();
#ifdef EIDOLON_TUNE_VARIANT
    tune_run();
#endif
#if defined(EIDOLON_CPU_FIXTURE) && !defined(EIDOLON_GENERATIONS)
    const bool vector_ok = cpu_dispatch_test(EIDOLON_CPU_FIXTURE == 1);
#ifdef EIDOLON_CATALOG_CANDIDATE
    if (!vector_ok) {
        serial_write("EIDOLON_CATALOG_RUNTIME_REFUSE\n");
        eidolon_park();
    }
#else
    (void)vector_ok;
#endif
#endif
    inventory result = {0};
#ifdef EIDOLON_PCI_ECAM
    result.extended=q35_pci_ecam_start(handoff);
    if (result.extended) {
        serial_write("EIDOLON_PCI_CONFIG ecam segment=0000 base=");
        serial_hex(handoff->ecam.base);
        serial_write(" buses=");
        serial_hex_width(handoff->ecam.first,2);
        serial_write("-");
        serial_hex_width(handoff->ecam.last,2);
        serial_write("\n");
    } else serial_write("EIDOLON_PCI_CONFIG legacy\n");
#endif
    pci_enumerate(PCI_INVENTORY_READ, inspect_function, &result);
#ifdef EIDOLON_PCI_ECAM
    q35_pci_ecam_stop();
#endif
    if (!result.selected) serial_write("EIDOLON_CELL_NONE\n");
    compose_emit(&result.plan, serial_write);
    serial_write("EIDOLON_PCI_DONE functions=");
    serial_hex_width(result.functions, 4);
    serial_write(" selected=");
    serial_hex_width(result.selected, 4);
    serial_write("\n");
#if EIDOLON_BLOCK_TEST_MODE
#if defined(EIDOLON_OBJECT_BOOT) || defined(EIDOLON_NATIVE_FS)
    if (result.fixture_nvme) nvme_fixture(&result.fixture,handoff->trial);
    else
#endif
    if (result.fixture_found)
#ifdef EIDOLON_NATIVE_FS
        serial_write("EIDOLON_BLOCK_FAIL reason=no-nvme-volume\n");
#else
        block_fixture_test(&result.fixture, EIDOLON_BLOCK_TEST_MODE, handoff->trial);
#endif
    else
        serial_write("EIDOLON_BLOCK_FAIL reason=no-fixture-device\n");
#endif
#ifdef EIDOLON_DRIVER_LAB
    driver_lab_run();
#endif
    eidolon_park();
}
