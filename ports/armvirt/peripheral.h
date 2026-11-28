#ifndef ARMVIRT_PERIPHERAL_H
#define ARMVIRT_PERIPHERAL_H
#include <stdint.h>

enum { AV_BLK=2, AV_RNG=4, AV_MAX_DATA=4096 };
enum { AV_HEADER=1, AV_INPUT=2, AV_STATUS=3 };
enum { AV_SIZE_MAX=2, AV_SEG_MAX=4, AV_RO=32, AV_BLK_SIZE=64 };
#define AV_VERSION_1 (UINT64_C(1)<<32)
#define AV_ACCESS_PLATFORM (UINT64_C(1)<<33)
struct av_caps {
    uint64_t offered, sectors;
    uint32_t kind, qmax, logical, segment_size, segments;
};
struct av_op { uint16_t kind, bytes; };
struct av_plan { uint16_t count, queue, bytes; struct av_op ops[4]; };
int av_compile(const struct av_caps *,struct av_plan *);
int av_verify(const struct av_caps *,const struct av_plan *);
void av_attach(uint64_t base,uint64_t span,uint32_t irq_parent,uint32_t irq_type,
               uint32_t irq_line,uint32_t irq_flags);
#endif
