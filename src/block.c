#include <stddef.h>
#include <stdint.h>
#include "block.h"
#include "cells.h"
#include "serial.h"
#include "x86_io.h"
#include "txn.h"
#include "trial_wire.h"

enum {
    SECTOR_BYTES = 512, FIXTURE_SECTORS = 2048, TEST_SECTOR = 8,
    QSIZE = 8, POLL_LIMIT = 10000000,
    ACKNOWLEDGE = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8,
    NEEDS_RESET = 64, FAILED = 128,
    FEATURE_VERSION_1_HIGH = 1, FEATURE_RO = 1u << 5, FEATURE_FLUSH = 1u << 9,
    T_IN = 0, T_OUT = 1, T_FLUSH = 4,
    DESC_NEXT = 1, DESC_WRITE = 2, AVAIL_NO_IRQ = 1,
};
enum {
    C_DEVICE_FEATURE_SELECT = 0, C_DEVICE_FEATURE = 4,
    C_DRIVER_FEATURE_SELECT = 8, C_DRIVER_FEATURE = 12,
    C_NUM_QUEUES = 18, C_STATUS = 20, C_GENERATION = 21,
    C_QUEUE_SELECT = 22, C_QUEUE_SIZE = 24,
    C_QUEUE_ENABLE = 28, C_QUEUE_NOTIFY_OFF = 30,
    C_QUEUE_DESC = 32, C_QUEUE_DRIVER = 40, C_QUEUE_DEVICE = 48,
};
typedef struct { uint64_t addr; uint32_t len; uint16_t flags, next; } descriptor;
typedef struct { uint16_t flags, idx, ring[QSIZE]; } avail_ring;
typedef struct { uint32_t id, len; } used_entry;
typedef struct { uint16_t flags, idx; used_entry ring[QSIZE]; } used_ring;
typedef struct { uint32_t type, reserved; uint64_t sector; } request_header;
_Static_assert(sizeof(descriptor) == 16, "descriptor ABI");
_Static_assert(offsetof(avail_ring, ring) == 4, "available ring ABI");
_Static_assert(offsetof(used_ring, ring) == 4 && sizeof(used_entry) == 8, "used ring ABI");
_Static_assert(sizeof(request_header) == 16, "block request ABI");

/* The reference guest still uses UEFI's identity mappings. DMA is coherent on
 * this one-CPU Q35 fixture and buffers remain reserved until guest exit.
 * These are not portable DMA addresses or an IOMMU policy. */
_Alignas(16) static descriptor desc[QSIZE];
_Alignas(2) static avail_ring avail;
_Alignas(4) static volatile used_ring used;
_Alignas(16) static request_header request;
_Alignas(16) static uint8_t transfer[SECTOR_BYTES];
static volatile uint8_t request_status;
static const char fixture_tag[] = "EIDOLON_M3_SCRATCH_V1";
static const char txn_tag[] = "EIDOLON_M4_TXN_V1";

typedef struct {
    pci_address address;
    uintptr_t common, device, notify;
    uint64_t sectors;
    uint32_t features;
    uint16_t submitted, completed, old_command;
    unsigned command_enabled, alive;
} block_device;

enum result { OK, IO_ERROR, READONLY, BAD_RANGE };

static void fence(void) { __asm__ volatile ("mfence" ::: "memory"); }
static void pause_cpu(void) { __asm__ volatile ("pause"); }
static inline uint8_t mmio8(uintptr_t a) { return *(volatile uint8_t *)a; }
static inline uint16_t mmio16(uintptr_t a) { return *(volatile uint16_t *)a; }
static inline uint32_t mmio32(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void write8(uintptr_t a, uint8_t x) { *(volatile uint8_t *)a = x; }
static inline void write16(uintptr_t a, uint16_t x) { *(volatile uint16_t *)a = x; }
static inline void write32(uintptr_t a, uint32_t x) { *(volatile uint32_t *)a = x; }
static void write64(uintptr_t a, uint64_t value) {
    write32(a, (uint32_t)value);
    write32(a + 4, (uint32_t)(value >> 32));
}
static uint64_t dma(const volatile void *ptr) { return (uint64_t)(uintptr_t)ptr; }

static uintptr_t mmio_base(pci_address a, const virtio_pci_region *region) {
    for (unsigned i = 0; i < 6; ++i) {
        const uint32_t low = q35_pci_read32(a, (uint8_t)(0x10u + i * 4u));
        const unsigned is64 = !(low & 1u) && (low & 6u) == 4u;
        if (i == region->bar) {
            if ((low & 1u) || ((low & 6u) && !is64) || (is64 && i == 5))
                return 0;
            uint64_t base = low & UINT32_C(0xfffffff0);
            if (is64)
                base |= (uint64_t)q35_pci_read32(a, (uint8_t)(0x14u + i * 4u)) << 32;
            /* Require a nonzero, lower canonical assigned MMIO range. We do
             * not size/reprogram BARs in this firmware-assigned Q35 profile. */
            const uint64_t limit = UINT64_C(1) << 47;
            if (!base || base >= limit ||
                (uint64_t)region->offset + region->length > limit - base)
                return 0;
            return (uintptr_t)(base + region->offset);
        }
        if (is64) ++i;
    }
    return 0;
}

static int device_reset(uintptr_t common) {
    write8(common + C_STATUS, 0);
    for (unsigned i = 0; i < POLL_LIMIT; ++i) {
        if (mmio8(common + C_STATUS) == 0) return 1;
        pause_cpu();
    }
    return 0;
}

static int finish(block_device *blk) {
    if (!blk->command_enabled) return 1;
    const int reset = device_reset(blk->common);
    blk->alive = 0;
    q35_pci_write_command(blk->address, blk->old_command);
    return reset;
}

static const char *setup(block_device *blk, const pci_function *f) {
    virtio_pci_layout layout;
    if (!virtio_block_pci_layout(f, q35_pci_read32, &layout)) return "pci-layout";
    blk->address = f->address;
    const uintptr_t c = mmio_base(f->address, &layout.common);
    const uintptr_t notify_base = mmio_base(f->address, &layout.notify);
    blk->device = mmio_base(f->address, &layout.device);
    if (!c || !notify_base || !blk->device) return "unassigned-or-non-mmio-bar";
    blk->common = c;

    blk->old_command = (uint16_t)q35_pci_read32(f->address, 0x04);
    /* Set memory space, bus mastering and interrupt-disable; preserve status
     * bits by writing just the 16-bit command register. */
    q35_pci_write_command(f->address, (uint16_t)(blk->old_command | 0x0406u));
    blk->command_enabled = 1;
    if (!device_reset(c)) return "reset";
    write8(c + C_STATUS, ACKNOWLEDGE);
    write8(c + C_STATUS, ACKNOWLEDGE | DRIVER);
    write32(c + C_DEVICE_FEATURE_SELECT, 0);
    const uint32_t offered = mmio32(c + C_DEVICE_FEATURE);
    write32(c + C_DEVICE_FEATURE_SELECT, 1);
    if (!(mmio32(c + C_DEVICE_FEATURE) & FEATURE_VERSION_1_HIGH))
        return "missing-version-1";
    blk->features = offered & (FEATURE_RO | FEATURE_FLUSH);
    /* Never test mutating a writable target without an explicit FLUSH. */
    if (!(blk->features & (FEATURE_RO | FEATURE_FLUSH))) return "missing-flush";
    write32(c + C_DRIVER_FEATURE_SELECT, 0);
    write32(c + C_DRIVER_FEATURE, blk->features);
    write32(c + C_DRIVER_FEATURE_SELECT, 1);
    write32(c + C_DRIVER_FEATURE, FEATURE_VERSION_1_HIGH);
    write8(c + C_STATUS, ACKNOWLEDGE | DRIVER | FEATURES_OK);
    if (!(mmio8(c + C_STATUS) & FEATURES_OK)) return "features-rejected";

    unsigned valid_capacity = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const uint8_t g = mmio8(c + C_GENERATION);
        const uint32_t lo = mmio32(blk->device);
        const uint32_t hi = mmio32(blk->device + 4);
        if (g != mmio8(c + C_GENERATION)) continue;
        blk->sectors = ((uint64_t)hi << 32) | lo;
        valid_capacity = 1;
        break;
    }
    if (!valid_capacity || blk->sectors != FIXTURE_SECTORS) return "fixture-capacity";
    if (!mmio16(c + C_NUM_QUEUES)) return "no-queues";
    write16(c + C_QUEUE_SELECT, 0);
    if (mmio16(c + C_QUEUE_ENABLE) || mmio16(c + C_QUEUE_SIZE) < QSIZE)
        return "queue-unavailable";

    const uint64_t displacement = (uint64_t)mmio16(c + C_QUEUE_NOTIFY_OFF) *
                                  layout.notify_multiplier;
    if ((displacement & 1u) || displacement + 2u > layout.notify.length)
        return "notify-outside-capability";
    blk->notify = notify_base + (uintptr_t)displacement;
    avail.flags = AVAIL_NO_IRQ;
    avail.idx = 0;
    write16(c + C_QUEUE_SIZE, QSIZE);
    write64(c + C_QUEUE_DESC, dma(desc));
    write64(c + C_QUEUE_DRIVER, dma(&avail));
    write64(c + C_QUEUE_DEVICE, dma(&used));
    fence();
    write16(c + C_QUEUE_ENABLE, 1);
    if (!mmio16(c + C_QUEUE_ENABLE)) return "queue-enable";
    write8(c + C_STATUS, ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK);
    const uint8_t live = mmio8(c + C_STATUS);
    if (!(live & DRIVER_OK) || (live & (NEEDS_RESET | FAILED))) return "driver-not-live";
    blk->alive = 1;
    return NULL;
}

static enum result submit(block_device *blk, uint32_t op, uint64_t sector) {
    if (!blk->alive) return IO_ERROR;
    if (op != T_FLUSH && sector >= blk->sectors) return BAD_RANGE;
    if (op == T_OUT && (blk->features & FEATURE_RO)) return READONLY;
    if (op == T_FLUSH && !(blk->features & FEATURE_FLUSH)) return IO_ERROR;
    if (mmio8(blk->common + C_STATUS) & (NEEDS_RESET | FAILED)) return IO_ERROR;

    request.type = op;
    request.reserved = 0;
    request.sector = sector;
    request_status = 0xff;
    desc[0] = (descriptor){dma(&request), sizeof(request), DESC_NEXT, op == T_FLUSH ? 2 : 1};
    if (op != T_FLUSH)
        desc[1] = (descriptor){dma(transfer), sizeof(transfer),
                               (uint16_t)(DESC_NEXT | (op == T_IN ? DESC_WRITE : 0)), 2};
    desc[2] = (descriptor){dma(&request_status), 1, DESC_WRITE, 0};

    avail.ring[blk->submitted % QSIZE] = 0;
    fence();
    ++blk->submitted;
    avail.idx = blk->submitted;
    fence();
    write16(blk->notify, 0); /* queue 0; NOTIFICATION_DATA not negotiated. */

    for (unsigned i = 0; i < POLL_LIMIT; ++i) {
        const uint16_t idx = used.idx;
        if (idx != blk->completed) {
            fence();
            const volatile used_entry *e = &used.ring[blk->completed % QSIZE];
            const uint32_t len = e->len;
            const uint32_t id = e->id;
            if (idx != (uint16_t)(blk->completed + 1u) || id != 0 ||
                len != (op == T_IN ? SECTOR_BYTES + 1u : 1u) || request_status != 0)
                break;
            ++blk->completed;
            return OK;
        }
        pause_cpu();
    }

    /* No retry/reuse of possibly in-flight DMA buffers; caller resets/parks. */
    blk->alive = 0;
    return IO_ERROR;
}

static int txn_io(void *device, uint32_t op, uint64_t sector) {
    return submit(device, op, sector) == OK;
}

static uint8_t sentinel(unsigned i) { return (uint8_t)(0x5au + 17u * i); }

static void fail(block_device *blk, const char *reason) {
    if (blk->command_enabled)
        write8(blk->common + C_STATUS, mmio8(blk->common + C_STATUS) | FAILED);
    const int reset = finish(blk);
    serial_write("EIDOLON_BLOCK_FAIL reason=");
    serial_write(reason);
    if (!reset) serial_write(" reset=timeout");
    serial_write("\n");
}

static void done(block_device *blk, const char *operation) {
    if (!finish(blk)) {
        serial_write("EIDOLON_BLOCK_FAIL reason=final-reset\n");
        return;
    }
    serial_write("EIDOLON_BLOCK_DONE operation=");
    serial_write(operation);
    serial_write(" submitted=");
    serial_hex_width(blk->submitted, 4);
    serial_write(" completed=");
    serial_hex_width(blk->completed, 4);
    serial_write("\n");
}

void block_fixture_test(const pci_function *function, unsigned mode, const struct trial_options *trial_options) {
    block_device blk = {0};
    const char *error = setup(&blk, function);
    if (error) { fail(&blk, error); return; }
    serial_write("EIDOLON_BLOCK_READY sectors=");
    serial_hex(blk.sectors);
    serial_write(" features=");
    serial_hex_width(blk.features, 4);
    serial_write(" queue=0008\n");

    if (submit(&blk, T_IN, 0) != OK) { fail(&blk, "read-label"); return; }
#if defined(EIDOLON_TRIAL_SLOT) && !defined(EIDOLON_BOOTFS)
    if (mode >= 5) {
        if (!tw_tagged(transfer)) { done(&blk, "reject-label"); return; }
        const txn_fixture fixture = {&blk, transfer, txn_io, blk.features & FEATURE_RO};
#ifdef EIDOLON_GENERATIONS
        generation_run(&fixture, trial_options);
#else
        tw_kernel(&fixture, mode - 5, trial_options);
#endif
        done(&blk, "trial");
        return;
    }
#else
    (void)trial_options;
#endif
    const char *tag = mode >= 3 ? txn_tag : fixture_tag;
    const size_t tag_length = mode >= 3 ? sizeof(txn_tag) - 1u : sizeof(fixture_tag) - 1u;
    for (unsigned i = 0; i < SECTOR_BYTES; ++i) {
        const uint8_t expected = i < tag_length ? (uint8_t)tag[i] : 0;
        if (transfer[i] != expected) { done(&blk, "reject-label"); return; }
    }

    if (mode >= 3) {
        const txn_fixture fixture = {&blk, transfer, txn_io, blk.features & FEATURE_RO};
        const char *txn_error = txn_run(&fixture, mode == 4);
        if (txn_error) fail(&blk, txn_error);
        else done(&blk, mode == 4 ? "txn-recover" : "txn-publish");
        return;
    }

    if (submit(&blk, T_IN, TEST_SECTOR) != OK) { fail(&blk, "read-sector"); return; }
    for (unsigned i = 0; i < SECTOR_BYTES; ++i) {
        if (transfer[i] != (mode == 2 ? sentinel(i) : 0)) {
            fail(&blk, "unexpected-initial-bytes");
            return;
        }
    }
    if (mode == 2) { done(&blk, "reopen-read"); return; }
    if (submit(&blk, T_IN, blk.sectors) != BAD_RANGE) {
        fail(&blk, "out-of-range-not-refused");
        return;
    }
    for (unsigned i = 0; i < SECTOR_BYTES; ++i) transfer[i] = sentinel(i);
    const uint16_t before_write = blk.submitted;
    const enum result result = submit(&blk, T_OUT, TEST_SECTOR);
    if (blk.features & FEATURE_RO) {
        if (result != READONLY || blk.submitted != before_write)
            fail(&blk, "readonly-write-not-refused");
        else
            done(&blk, "readonly-refused");
        return;
    }
    if (result != OK) { fail(&blk, "write-sector"); return; }
    if (submit(&blk, T_FLUSH, 0) != OK) { fail(&blk, "flush"); return; }
    /* Force both rings to wrap slots and reject a stale buffer each time. */
    for (unsigned reads = 0; reads < QSIZE + 1; ++reads) {
        for (unsigned i = 0; i < SECTOR_BYTES; ++i) transfer[i] = (uint8_t)~sentinel(i);
        if (submit(&blk, T_IN, TEST_SECTOR) != OK) { fail(&blk, "readback"); return; }
        for (unsigned i = 0; i < SECTOR_BYTES; ++i) {
            if (transfer[i] != sentinel(i)) { fail(&blk, "invalid-readback"); return; }
        }
    }
    done(&blk, "write-flush-read");
}
