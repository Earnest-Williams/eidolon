#include "frame_seed.h"
#include "backing_spans.h"

_Static_assert((unsigned)FP_BYTES==(unsigned)BP_PAGE,"physical frame size");
static bp_plan plan;
static fp_run descriptors[FP_INTEGRATED_FRAMES];
static fp_pool pool;

static uint8_t *resolve(const void *p,unsigned i) {
    return (uint8_t *)(uintptr_t)bp_address(p,i,0);
}
int frame_seed_init(const eidolon_handoff *h) {
#if defined(EIDOLON_FRAME_SPREAD_TEST) || defined(EIDOLON_RT_SPREAD_TEST)
    const unsigned chunk=256,gap=16;
#else
    const unsigned chunk=0,gap=0;
#endif
#if defined(EIDOLON_NATIVE_BROKER)
    const unsigned frames=FP_INTEGRATED_FRAMES;
#elif defined(EIDOLON_RT_DEMAND)
#ifdef EIDOLON_PKG_CODECS
    const unsigned frames=FP_MAX_FRAMES;
#else
    const unsigned frames=FP_NATIVE_POOL_FRAMES;
#endif
#else
    const unsigned frames=FP_CAPACITY;
#endif
    if(pool.frames || !bp_select(h,frames,chunk,gap,&plan)) return 0;
    if(!fp_init_spans(&pool,descriptors,plan.pages,frames,resolve,&plan,
                      FRAME_SEED_RECOVERY_FRAMES,FRAME_SEED_RECOVERY_OWNER)) return 0;
#if defined(EIDOLON_BROKER_CLIENT_LEASES) || defined(EIDOLON_NVME_FRAME_LEASES)
    const fp_budget budgets[]={
#if defined(EIDOLON_NATIVE_BROKER)
        {FRAME_SEED_BROKER_BASE+3,FP_NATIVE_BROKER_SLOT_FRAMES,FP_NATIVE_BROKER_SLOT_FRAMES,0},
        {FRAME_SEED_BROKER_BASE+4,FP_NATIVE_BROKER_SLOT_FRAMES,FP_NATIVE_BROKER_SLOT_FRAMES,0},
#elif defined(EIDOLON_BROKER_CLIENT_LEASES)
        {1,6,6,0},{2,6,6,0},{3,6,6,0},{4,6,6,0},
#endif
#ifdef EIDOLON_RT_DEMAND
        {FRAME_SEED_NATIVE_PARENT,FP_CAPACITY+FP_NATIVE_FIXED_FRAMES,FP_CAPACITY+FP_NATIVE_FIXED_FRAMES,0},
#ifdef EIDOLON_PKG_CODECS
        {FRAME_SEED_CODEC_PARENT,FP_NATIVE_CODEC_FRAMES,FP_NATIVE_CODEC_FRAMES,0},
#endif
#endif
#ifdef EIDOLON_NVME_FRAME_LEASES
        {FRAME_SEED_NVME_OWNER,FRAME_SEED_NVME_FRAMES,FRAME_SEED_NVME_FRAMES,0},
#endif
    };
    return fp_configure(&pool,budgets,sizeof(budgets)/sizeof(budgets[0]));
#else
    return 1;
#endif
}
fp_pool *frame_seed_pool(void) { return pool.frames?&pool:0; }
/* Only the seed knows the actual descriptor backing and its capacity. */
int frame_seed_summary(fp_summary *sum,fp_owner_row *rows,unsigned max) {
    if(pool.runs!=descriptors || !pool.frames ||
       pool.frames>sizeof(descriptors)/sizeof(*descriptors)) return 0;
    return fp_summarize(&pool,sum,rows,max);
}
unsigned frame_seed_span(unsigned index) {
    unsigned span=0;
    (void)bp_address(&plan,index,&span);
    return span;
}
