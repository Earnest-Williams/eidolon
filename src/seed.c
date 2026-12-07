#include "efi.h"
#include "handoff.h"
#include "serial.h"
#ifdef EIDOLON_SEED_ACPI
#include "probe_acpi.h"
#endif
#if defined(EIDOLON_DISPLAY_PROBE) || defined(EIDOLON_SEED_DISPLAY)
#include "display.h"
#endif
#ifdef EIDOLON_TRIAL_SLOT
#include "trial_wire.h"
static struct trial_options trial;
static const efi_guid loaded_image_guid = EFI_LOADED_IMAGE_GUID;
#endif

#ifndef EIDOLON_TEST_STALE_KEY
#define EIDOLON_TEST_STALE_KEY 0
#endif

enum { MAX_ATTEMPTS = 4 };
/* Loaded image data survives handoff. Keep a fixed buffer so a failed
 * ExitBootServices can retry without using any other firmware service. */
_Alignas(16) static unsigned char map[128 * 1024];
/* The initialized pointer also gives the PE linker a base relocation. */
static eidolon_handoff handoff = { .memory_map = map, .rtc_century = -1, .ps2_8042 = -1, .irq = { .status = -1 } };

efi_status efi_main(efi_handle image, efi_system_table *st);
static _Noreturn void fail(efi_status status) {
    serial_init();
    serial_write("\nEIDOLON_BOOT_FAIL status=");
    serial_hex(status);
    serial_write(" attempts=");
    serial_hex(handoff.exit_attempt);
    serial_write("\n");
    eidolon_park();
}

extern const unsigned char __ImageBase[];
static uint32_t field(const unsigned char *p, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= (uint32_t)p[i] << (8 * i);
    return v;
}
/* If firmware loaded this image above EIDOLON_IMAGE_CEILING, copy it
 * below, apply its base relocations to the copy and continue there. This
 * runs before any static data is written, so the copy is the image as
 * loaded. On any doubt it returns and the image runs where it is; the
 * kernel then makes its own check. The first copy stays allocated. */
static void move_below_ceiling(efi_handle image, efi_system_table *st) {
    enum { PE_PAGE = 4096, DIR64 = 10 };
    const unsigned char *base = __ImageBase;
    if (field(base, 2) != 0x5a4d) return;
    const uint32_t pe = field(base + 60, 4);
    if (pe > PE_PAGE - 24 - 160 || field(base + pe, 4) != 0x4550 || field(base + pe + 24, 2) != 0x20b) return;
    const unsigned char *optional = base + pe + 24;
    const uint64_t size = field(optional + 56, 4);
    if (!size || size % PE_PAGE) return;
    if ((uintptr_t)base < EIDOLON_IMAGE_CEILING && size <= EIDOLON_IMAGE_CEILING - (uintptr_t)base) return;
    const uint32_t at = field(optional + 112 + 5 * 8, 4), bytes = field(optional + 112 + 5 * 8 + 4, 4);
    if (field(optional + 108, 4) < 6 || !at || !bytes || at > size || bytes > size - at) return;
    /* Check every block before anything is allocated or changed. */
    const unsigned char *blocks = base + at;
    for (uint32_t off = 0; off < bytes;) {
        if (bytes - off < 8) return;
        const uint32_t page = field(blocks + off, 4), block = field(blocks + off + 4, 4);
        if (block < 8 || block % 2 || block > bytes - off || page % PE_PAGE || page > size - PE_PAGE) return;
        for (uint32_t i = 8; i < block; i += 2) {
            const uint32_t entry = field(blocks + off + i, 2);
            if (entry >> 12 == DIR64 ? (entry & 0xfff) > PE_PAGE - 8 : entry >> 12 != 0) return;
        }
        off += block;
    }
    uint64_t low = EIDOLON_IMAGE_CEILING - 1;
    /* AllocateMaxAddress, EfiLoaderCode. */
    if (st->boot_services->allocate_pages(1, 1, size / PE_PAGE, &low) != EFI_SUCCESS ||
        (low & (PE_PAGE - 1)) || low > EIDOLON_IMAGE_CEILING - size) return;
    volatile uint64_t *to = (volatile uint64_t *)(uintptr_t)low;
    const uint64_t *from = (const uint64_t *)(const void *)base;
    for (uint64_t i = 0; i < size / 8; ++i) to[i] = from[i];
    const uint64_t delta = low - (uint64_t)(uintptr_t)base;
    volatile unsigned char *copy = (volatile unsigned char *)(uintptr_t)low;
    for (uint32_t off = 0; off < bytes;) {
        const uint32_t page = field(blocks + off, 4), block = field(blocks + off + 4, 4);
        for (uint32_t i = 8; i < block; i += 2) {
            const uint32_t entry = field(blocks + off + i, 2);
            if (entry >> 12 != DIR64) continue;
            volatile unsigned char *slot = copy + page + (entry & 0xfff);
            uint64_t value = 0;
            for (unsigned b = 0; b < 8; ++b) value |= (uint64_t)slot[b] << (8 * b);
            value += delta;
            for (unsigned b = 0; b < 8; ++b) slot[b] = (unsigned char)(value >> (8 * b));
        }
        off += block;
    }
    efi_status (*moved)(efi_handle, efi_system_table *) =
        (efi_status (*)(efi_handle, efi_system_table *))((uintptr_t)efi_main + (uintptr_t)delta);
    (void)moved(image, st);
    eidolon_park();
}

efi_status efi_main(efi_handle image, efi_system_table *st) {
    move_below_ceiling(image, st);
    efi_get_memory_map get_map = st->boot_services->get_memory_map;
    efi_exit_boot_services exit_services = st->boot_services->exit_boot_services;
    efi_status status = EFI_INVALID_PARAMETER;

#ifdef EIDOLON_TRIAL_SLOT
    void *protocol = 0;
    if (st->boot_services->handle_protocol(image, &loaded_image_guid, &protocol) != EFI_SUCCESS || !protocol)
        fail(EFI_INVALID_PARAMETER);
    const efi_loaded_image *loaded = protocol;
    if (loaded->load_options_size != sizeof(trial) || !loaded->load_options) fail(EFI_INVALID_PARAMETER);
    const struct trial_options *source = loaded->load_options;
    trial.magic = source->magic;
    trial.attempt = source->attempt;
    trial.slot = source->slot;
    trial.watchdog_mode = source->watchdog_mode;
    trial.pair.generation = source->pair.generation;
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        trial.pair.build[i] = source->pair.build[i];
        trial.pair.state[i] = source->pair.state[i];
    }
    handoff.trial = &trial;
#endif

#if defined(EIDOLON_DISPLAY_PROBE) || defined(EIDOLON_SEED_DISPLAY)
    /* Images that link the framebuffer console record the GOP mode. */
    eidolon_capture_display(&handoff.display, st);
#endif
#ifdef EIDOLON_SEED_ACPI
    /* Only images that run the kernel clock link the ACPI walk; others,
       such as the size-bounded bootfs kernels, report no FADT. */
    handoff.rtc_century = acpi_rtc_century(st);
#endif
#if defined(EIDOLON_SEED_ACPI) && defined(EIDOLON_SEED_DISPLAY)
    /* Console images also take the keyboard flag and interrupt routing;
       the size-bounded kernels do not link them. */
    handoff.ps2_8042 = probe_8042_advertised(st);
    (void)acpi_irq_routing(st, &handoff.irq);
#endif
#ifdef EIDOLON_SEED_ECAM
    (void)acpi_pci_ecam(st, &handoff.ecam);
#endif
#ifdef EIDOLON_AP_PROBE
    if(acpi_processor_boot(st,&handoff.processors) && handoff.processors.count>1) {
        uint64_t low=UINT64_C(0x9ffff);
        if(st->boot_services->allocate_pages(1,2,1,&low)==EFI_SUCCESS &&
           low>=4096 && low<=UINT64_C(0x9f000) && !(low&4095))
            handoff.processors.trampoline=low;
    }
#endif
    for (uint32_t attempt = 1; attempt <= MAX_ATTEMPTS; ++attempt) {
        size_t key;
        handoff.exit_attempt = attempt;
        handoff.map_bytes = sizeof(map);
        status = get_map(&handoff.map_bytes, (efi_memory_descriptor *)map,
                         &key, &handoff.descriptor_bytes, &handoff.descriptor_version);
        if (status != EFI_SUCCESS) fail(status);
        if (handoff.descriptor_bytes < sizeof(efi_memory_descriptor) ||
            !handoff.map_bytes || handoff.map_bytes > sizeof(map) ||
            handoff.map_bytes % handoff.descriptor_bytes != 0)
            fail(EFI_BAD_BUFFER_SIZE);

#if EIDOLON_TEST_STALE_KEY != 0
        /* Test variants exercise the firmware's real rejection path. */
        if (EIDOLON_TEST_STALE_KEY == 2 || attempt == 1) key ^= (size_t)1 << 63;
#endif
        /* Do not call any firmware service between GetMemoryMap and this. */
        status = exit_services(image, key);
        if (status == EFI_SUCCESS) eidolon_enter_kernel(&handoff);
        if (status != EFI_INVALID_PARAMETER) fail(status);
    }
    fail(status);
}
