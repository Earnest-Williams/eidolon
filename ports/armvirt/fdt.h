#ifndef EIDOLON_ARMVIRT_FDT_H
#define EIDOLON_ARMVIRT_FDT_H
#include <stddef.h>
#include <stdint.h>
enum av_event { AV_BEGIN, AV_PROP, AV_END, AV_RESERVE };
typedef int (*av_event_fn)(void *,enum av_event,const char *,const uint8_t *,uint32_t);
uint32_t av_be32(const uint8_t *);
int av_fdt(const uint8_t *,size_t,av_event_fn,void *);
#endif
