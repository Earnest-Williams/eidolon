#ifndef EIDOLON_HANDOFF_H
#define EIDOLON_HANDOFF_H
#include <stddef.h>
#include <stdint.h>

struct trial_options;
typedef struct {
    const void *memory_map;
    size_t map_bytes;
    size_t descriptor_bytes;
    uint32_t descriptor_version;
    uint32_t exit_attempt;
    const struct trial_options *trial;
} eidolon_handoff;

_Noreturn void eidolon_enter_kernel(const eidolon_handoff *handoff);
_Noreturn void eidolon_park(void);
#endif
