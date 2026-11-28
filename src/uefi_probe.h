#ifndef EIDOLON_UEFI_PROBE_H
#define EIDOLON_UEFI_PROBE_H
#include "efi.h"
typedef struct {uint16_t scan, chr;} probe_key;
typedef struct probe_input probe_input;
typedef struct probe_output probe_output;
struct probe_input {
    efi_unused_fn reset;
    efi_status (*read_key)(probe_input *, probe_key *);
    void *wait_event;
};
struct probe_output {
    efi_unused_fn reset;
    efi_status (*output_string)(probe_output *, const uint16_t *);
};
typedef struct probe_file probe_file;
struct probe_file {
    uint64_t revision;
    efi_status (*open)(probe_file *, probe_file **, const uint16_t *, uint64_t, uint64_t);
    efi_status (*close)(probe_file *);
    efi_unused_fn delete; /* never called */
    efi_status (*read)(probe_file *, size_t *, void *);
};
typedef struct probe_fs probe_fs;
struct probe_fs {
    uint64_t revision;
    efi_status (*open_volume)(probe_fs *, probe_file **);
};
#define EFI_SIMPLE_FS_GUID {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}}
#define EFI_DEVICE_PATH_GUID {0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}}
_Static_assert(offsetof(probe_file, read) == 32, "File.Read ABI");
_Static_assert(offsetof(probe_input, wait_event) == 16, "WaitForKey ABI");
typedef struct {
    uint32_t version, width, height, pixel_format, masks[4], stride;
} probe_gop_info;
typedef struct {
    uint32_t max_mode, mode;
    probe_gop_info *info;
    size_t info_size;
    uint64_t base;
    size_t bytes;
} probe_gop_mode;
typedef struct {
    efi_unused_fn query_mode, set_mode, blt;
    probe_gop_mode *mode;
} probe_gop;
#define EFI_GOP_GUID {0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}}
typedef struct {
    volatile uint32_t *pixels;
    uint32_t width, height, stride;
    unsigned checksum_ok, sha_binding, ps2_advertised;
} probe_native_state;
_Noreturn void probe_enter_native(const probe_native_state *);
#endif
