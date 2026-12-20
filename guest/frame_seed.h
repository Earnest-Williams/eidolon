#ifndef EIDOLON_FRAME_SEED_H
#define EIDOLON_FRAME_SEED_H
#include "frame_pool.h"
#include "../src/handoff.h"
enum { FRAME_SEED_RECOVERY_FRAMES=16, FRAME_SEED_NVME_FRAMES=5 };
#define FRAME_SEED_NATIVE_PARENT UINT64_C(1)
#define FRAME_SEED_CODEC_PARENT UINT64_C(2)
/* Replay recordings (guest/kernel_record.inc): never a program's frames. */
#define FRAME_SEED_RECORD_PARENT UINT64_C(3)
#define FRAME_SEED_BROKER_BASE (UINT64_C(1)<<63)
#define FRAME_SEED_RECOVERY_OWNER UINT64_MAX
#define FRAME_SEED_NVME_OWNER (UINT64_MAX-1)
int frame_seed_init(const eidolon_handoff *);
fp_pool *frame_seed_pool(void);
int frame_seed_summary(fp_summary *,fp_owner_row *,unsigned max);
unsigned frame_seed_span(unsigned index);
/* The pool index of a physical frame address, if the pool holds it. */
int frame_seed_index(uint64_t physical,unsigned *index);
#endif
