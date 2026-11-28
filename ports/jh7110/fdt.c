#include <stddef.h>
#include <stdint.h>
#include "fdt.h"

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static int same(const uint8_t *p, uint32_t n, const char *s) {
    for (uint32_t i = 0; i < n; ++i) {
        if (p[i] != (uint8_t)s[i]) return 0;
        if (!p[i]) return 1;
    }
    return 0;
}

static enum vf2_profile compatible(const uint8_t *s, uint32_t n) {
    unsigned hit = 0;
    for (uint32_t i = 0; i < n;) {
        uint32_t len = 0;
        while (len < n - i && s[i + len]) ++len;
        if (!len || len == n - i) return VF2_FDT_INVALID;
        const uint8_t *p = s + i;
        if (same(p, len + 1, "starfive,visionfive-2-v1.2a")) hit |= 1;
        if (same(p, len + 1, "starfive,visionfive-2-v1.3b")) hit |= 2;
        if (same(p, len + 1, "starfive,visionfive-v2") ||
            same(p, len + 1, "starfive,visionfive2")) hit |= 4;
        if (same(p, len + 1, "starfive,jh7110")) hit |= 8;
        if (same(p, len + 1, "riscv-virtio")) hit |= 16;
        i += len + 1;
    }
    if (hit & 8) {
        if ((hit & 3) == 1) return VF2_V1_2A;
        if ((hit & 3) == 2) return VF2_V1_3B;
    }
    if (!(hit & 3) && (hit & 4)) return VF2_VENDOR;
    if (hit == 16) return VF2_QEMU_VIRT;
    return VF2_OTHER;
}

enum vf2_profile vf2_fdt_profile(const void *fdt) {
    const uint8_t *p = fdt;
    if (be32(p) != 0xd00dfeedu) return VF2_FDT_INVALID;
    const uint32_t total = be32(p + 4);
    if (total < 40 || total > 1u << 20 || be32(p + 20) < 17)
        return VF2_FDT_INVALID;
    const uint32_t so = be32(p + 8), no = be32(p + 12);
    const uint32_t sn = be32(p + 36), nn = be32(p + 32);
    if (so < 40 || (so & 3) || so > total || sn > total - so ||
        no < 40 || no > total || nn > total - no || sn < 8 ||
        (so < no + nn && no < so + sn)) return VF2_FDT_INVALID;
    const uint8_t *s = p + so, *names = p + no;
    if (be32(s) != 1 || be32(s + 4) != 0) return VF2_FDT_INVALID;
    enum vf2_profile found = VF2_OTHER;
    unsigned seen = 0;
    for (uint32_t i = 8; i <= sn - 4;) {
        uint32_t tag = be32(s + i);
        i += 4;
        if (tag == 4) continue; /* NOP */
        if (tag == 1 || tag == 2) return found; /* children or end of root */
        if (tag != 3 || sn - i < 8) break;
        uint32_t len = be32(s + i), name = be32(s + i + 4);
        i += 8;
        if (name >= nn || len > sn - i || ((len + 3u) & ~3u) > sn - i) break;
        if (same(names + name, nn - name, "compatible")) {
            if (seen++ || !len) return VF2_FDT_INVALID;
            found = compatible(s + i, len);
        }
        i += (len + 3u) & ~3u;
    }
    return VF2_FDT_INVALID;
}
