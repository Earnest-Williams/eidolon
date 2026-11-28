#ifndef EIDOLON_VF2_FDT_H
#define EIDOLON_VF2_FDT_H
enum vf2_profile {
    VF2_FDT_INVALID, VF2_OTHER, VF2_QEMU_VIRT, VF2_V1_2A, VF2_V1_3B, VF2_VENDOR,
};
enum vf2_profile vf2_fdt_profile(const void *fdt);
#endif
