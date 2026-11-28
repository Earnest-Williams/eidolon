#include "bootfs.h"
static efs bootfs_mount;
_Alignas(EFS_BLOCK) static uint8_t fs_probe[EFS_BLOCK],fs_capsule[BOOTFS_CAPSULE];
static efi_boot_services *fs_bs;

static int fs_read(void *ctx,uint64_t block,void *out) {
    efi_block_io *io=ctx;
    return read_blocks(io,block*(EFS_BLOCK/io->media->block_size),out,EFS_BLOCK);
}
static int bind_fs(const struct bootfs_binding *bind) {
    efi_handle *handles=0;
    size_t count=0;
    efi_block_io *found=0;
    uint64_t blocks=0;
    if(fs_bs->locate_handle_buffer(EFI_BY_PROTOCOL,&block_guid,0,&count,&handles)!=EFI_SUCCESS)
        return 0;
    for(size_t i=0;i<count;i++) {
        void *proto=0;
        if(fs_bs->handle_protocol(handles[i],&block_guid,&proto)!=EFI_SUCCESS || !proto) continue;
        efi_block_io *io=proto;
        const efi_block_media *m=io->media;
        if(!m || !m->present || m->partition || m->last_block==UINT64_MAX ||
           (m->block_size!=512 && m->block_size!=4096) ||
           (m->io_align>1 && EFS_BLOCK%m->io_align)) continue;
        uint64_t count_lba=m->last_block+1;
        unsigned scale=EFS_BLOCK/m->block_size;
        if(count_lba%scale) continue;
        uint64_t n=count_lba/scale;
        if(n<=EFS_FIRST_DATA+EFS_PIN_SPAN+1) continue;
        if(!fs_read(io,0,fs_probe) || !efs_media_uuid(fs_probe,bind->pin.uuid)) {
            if(!fs_read(io,n-1,fs_probe) || !efs_media_uuid(fs_probe,bind->pin.uuid)) continue;
        }
        if(found) { found=0; break; } /* clones are ambiguous */
        found=io; blocks=n;
    }
    (void)fs_bs->free_pool(handles);
    if(!found) return 0;
    const efs_device d={found,blocks,fs_read,0,0};
    return !efs_mount_expected(&bootfs_mount,d,bind->pin.uuid) &&
        bootfs_verify(&bootfs_mount,bind,fs_capsule);
}
