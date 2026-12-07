#ifndef EIDOLON_HANDOFF_H
#define EIDOLON_HANDOFF_H
#include <stddef.h>
#include <stdint.h>

/* The kernel image must lie below this address. Sandbox page tables map
   low memory one-to-one for the trap path, except the program range
   above this address, and they map nothing above 4 GiB. Firmware loads
   the image near the top of memory, so on a machine of 2 GiB or more
   the seed moves it down before anything else runs. */
#define EIDOLON_IMAGE_CEILING UINT64_C(0x60000000)

struct trial_options;
/* Interrupt routing from the ACPI MADT. status: 1 valid, 0 malformed,
   -1 no MADT (or this image did not look). ISA IRQ n is delivered on GSI
   isa_gsi[n] with MPS INTI flags isa_flags[n] (0 = bus default: edge,
   active high). */
typedef struct {
    int32_t status;
    uint32_t lapic_base, ioapic_base, ioapic_gsi_base, ioapic_count;
    uint8_t ioapic_id;
    uint32_t isa_gsi[16];
    uint16_t isa_flags[16];
    /* From the HPET table: the event timer block's MMIO base, 0 when the
       table is absent or malformed. */
    uint64_t hpet_base;
} eidolon_irq_routing;
/* The console GOP framebuffer; bytes is 0 when none was captured. */
typedef struct {
    uint64_t base, bytes;
    uint32_t width, height, stride, format;
} eidolon_display;
/* MCFG describes a bus-zero physical base; first/last bound valid buses.
   This x64 binding only accepts one segment-zero allocation. */
typedef struct {
    uint64_t base;
    uint8_t first, last;
} eidolon_ecam;
enum { EIDOLON_APIC_LIMIT=16 };
typedef struct {
    uint64_t trampoline;
    uint32_t lapic_base;
    unsigned count;
    uint8_t id[EIDOLON_APIC_LIMIT];
} eidolon_processor_boot;
typedef struct {
    const void *memory_map;
    size_t map_bytes;
    size_t descriptor_bytes;
    uint32_t descriptor_version;
    uint32_t exit_attempt;
    const struct trial_options *trial;
    /* From the FADT before ExitBootServices: the CMOS index of the RTC
       century register, 0 for none, -1 when no valid FADT was found. */
    int32_t rtc_century;
    /* From the same FADT: 1 if it advertises an 8042 controller, 0 if it
       does not, -1 if this image did not look. */
    int32_t ps2_8042;
    eidolon_display display;
    eidolon_irq_routing irq;
    eidolon_ecam ecam;
    eidolon_processor_boot processors;
} eidolon_handoff;

/* The handoff's rtc_century, kept by the kernel for later drivers. */
extern int32_t eidolon_rtc_century;
/* The whole handoff, for drivers that start after the kernel entry. The
   memory map it points to is loader data and stays valid. */
extern const eidolon_handoff *eidolon_boot_handoff;
_Noreturn void eidolon_enter_kernel(const eidolon_handoff *handoff);
_Noreturn void eidolon_park(void);
#endif
