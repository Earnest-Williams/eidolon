#ifndef EIDOLON_EFI_H
#define EIDOLON_EFI_H
#include <stddef.h>
#include <stdint.h>

/* Minimal x64 ABI surface from the UEFI System Table and Boot Services.
 * Clang's Windows x64 target already uses the Microsoft x64 calling convention. */
typedef uint64_t efi_status;
typedef void *efi_handle;
typedef void (*efi_unused_fn)(void);
typedef struct {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
} efi_table_header;

typedef struct {
    uint32_t type;
    uint32_t reserved;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attribute;
} efi_memory_descriptor;

typedef efi_status (*efi_allocate_pages)(uint32_t,uint32_t,size_t,uint64_t *);
typedef efi_status (*efi_get_memory_map)(
    size_t *, efi_memory_descriptor *, size_t *, size_t *, uint32_t *);
typedef efi_status (*efi_exit_boot_services)(efi_handle, size_t);

typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } efi_guid;
typedef efi_status (*efi_handle_protocol)(efi_handle, const efi_guid *, void **);
typedef efi_status (*efi_locate_handle_buffer)(uint32_t, const efi_guid *, void *, size_t *, efi_handle **);
typedef efi_status (*efi_load_image)(uint8_t, efi_handle, void *, void *, size_t, efi_handle *);
typedef efi_status (*efi_start_image)(efi_handle, size_t *, uint16_t **);
typedef efi_status (*efi_free_pool)(void *);
typedef efi_status (*efi_unload_image)(efi_handle);

typedef struct {
    efi_table_header hdr;
    efi_unused_fn raise_tpl, restore_tpl;
    efi_allocate_pages allocate_pages;
    efi_unused_fn free_pages;
    efi_get_memory_map get_memory_map;
    efi_unused_fn allocate_pool;
    efi_free_pool free_pool;
    efi_unused_fn before_wait_for_event[2];
    efi_status (*wait_for_event)(size_t, void **, size_t *);
    efi_unused_fn before_handle_protocol[6];
    efi_handle_protocol handle_protocol;
    efi_unused_fn before_load_image[5];
    efi_load_image load_image;
    efi_start_image start_image;
    efi_unused_fn exit;
    efi_unload_image unload_image;
    efi_exit_boot_services exit_boot_services;
    efi_unused_fn before_locate_handle_buffer[9];
    efi_locate_handle_buffer locate_handle_buffer;
} efi_boot_services;

typedef struct { efi_guid guid; const void *table; } efi_configuration_table;

typedef struct {
    efi_table_header hdr;
    void *firmware_vendor;
    uint32_t firmware_revision;
    void *console_in_handle;
    void *con_in;
    void *console_out_handle;
    void *con_out;
    void *standard_error_handle;
    void *std_err;
    void *runtime_services;
    efi_boot_services *boot_services;
    size_t configuration_count;
    const efi_configuration_table *configuration_table;
} efi_system_table;

typedef struct {
    uint32_t revision;
    efi_handle parent_handle;
    efi_system_table *system_table;
    efi_handle device_handle;
    void *file_path, *reserved;
    uint32_t load_options_size;
    void *load_options;
} efi_loaded_image;
#define EFI_LOADED_IMAGE_GUID {0x5b1b31a1, 0x9562, 0x11d2, {0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}}

typedef struct {
    uint32_t media_id;
    uint8_t removable, present, partition, readonly, write_caching;
    uint32_t block_size, io_align;
    uint64_t last_block;
} efi_block_media;
typedef struct efi_block_io efi_block_io;
struct efi_block_io {
    uint64_t revision;
    efi_block_media *media;
    efi_unused_fn reset;
    efi_status (*read_blocks)(efi_block_io *, uint32_t, uint64_t, size_t, void *);
    efi_status (*write_blocks)(efi_block_io *, uint32_t, uint64_t, size_t, void *);
    efi_status (*flush_blocks)(efi_block_io *);
};
#define EFI_BLOCK_IO_GUID {0x964e5b21, 0x6459, 0x11d2, {0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}}
#define EFI_BY_PROTOCOL 2u

#define EFI_SUCCESS UINT64_C(0)
#define EFI_INVALID_PARAMETER UINT64_C(0x8000000000000002)
#define EFI_BAD_BUFFER_SIZE UINT64_C(0x8000000000000004)
#define EFI_NOT_READY UINT64_C(0x8000000000000006)

_Static_assert(sizeof(void *) == 8 && sizeof(size_t) == 8, "UEFI x64 only");
_Static_assert(sizeof(efi_memory_descriptor) == 40, "memory descriptor ABI");
_Static_assert(offsetof(efi_system_table, configuration_table) == 112, "configuration table ABI");
_Static_assert(offsetof(efi_system_table, boot_services) == 96, "system table ABI");
_Static_assert(offsetof(efi_boot_services, allocate_pages) == 40, "AllocatePages ABI");
_Static_assert(offsetof(efi_boot_services, get_memory_map) == 56, "GetMemoryMap ABI");
_Static_assert(offsetof(efi_boot_services, exit_boot_services) == 232, "ExitBootServices ABI");
_Static_assert(offsetof(efi_boot_services, wait_for_event) == 96, "WaitForEvent ABI");
_Static_assert(offsetof(efi_boot_services, handle_protocol) == 152, "HandleProtocol ABI");
_Static_assert(offsetof(efi_boot_services, load_image) == 200, "LoadImage ABI");
_Static_assert(offsetof(efi_boot_services, locate_handle_buffer) == 312, "LocateHandleBuffer ABI");
_Static_assert(offsetof(efi_loaded_image, load_options) == 56, "LoadedImage ABI");
_Static_assert(offsetof(efi_block_media, last_block) == 24, "BlockMedia ABI");
#endif
