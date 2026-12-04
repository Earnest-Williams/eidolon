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

static _Noreturn void fail(efi_status status) {
    serial_init();
    serial_write("\nEIDOLON_BOOT_FAIL status=");
    serial_hex(status);
    serial_write(" attempts=");
    serial_hex(handoff.exit_attempt);
    serial_write("\n");
    eidolon_park();
}

efi_status efi_main(efi_handle image, efi_system_table *st) {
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
