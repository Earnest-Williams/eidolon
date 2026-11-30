#ifndef EIDOLON_HANDOFF_H
#define EIDOLON_HANDOFF_H
#include <stddef.h>
#include <stdint.h>

struct trial_options;
#ifdef EIDOLON_DISPLAY_PROBE
typedef struct {
    uint64_t base, bytes;
    uint32_t width, height, stride, format;
} eidolon_display;
#endif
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
#ifdef EIDOLON_DISPLAY_PROBE
    eidolon_display display;
#endif
} eidolon_handoff;

/* The handoff's rtc_century, kept by the kernel for later drivers. */
extern int32_t eidolon_rtc_century;
_Noreturn void eidolon_enter_kernel(const eidolon_handoff *handoff);
_Noreturn void eidolon_park(void);
#endif
