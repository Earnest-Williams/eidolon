#include "frame_seed.h"
#include "backing_spans.h"

_Static_assert((unsigned)FP_BYTES==(unsigned)BP_PAGE,"physical frame size");
/* Native images take every eligible frame the firmware reports, so
   programs can use the machine's memory. Fixture and spread-test images
   keep a fixed count: they test the allocator, not capacity. */
#if defined(EIDOLON_RT_DEMAND) && !defined(EIDOLON_RT_SPREAD_TEST)
#define FRAME_SEED_ALL 1
#endif
static bp_plan plan;
#ifdef FRAME_SEED_ALL
/* One descriptor per frame, in frames carved from the same memory. */
static fp_run *descriptors;
static unsigned descriptor_slots;
#else
static fp_run descriptors[FP_INTEGRATED_FRAMES];
static const unsigned descriptor_slots=FP_INTEGRATED_FRAMES;
#endif
static fp_pool pool;

static uint8_t *resolve(const void *p,unsigned i) {
    return (uint8_t *)(uintptr_t)bp_address(p,i,0);
}
#ifdef FRAME_SEED_ALL
/* Split the plan into frames and a contiguous descriptor table that has a
   slot for each of them. Fails if fewer than min frames remain. */
static int carve_descriptors(unsigned min) {
    const uint64_t slot=sizeof(fp_run), total=plan.pages;
    uint64_t frames=total*FP_BYTES/(FP_BYTES+slot);
    while(frames && (total-frames)*FP_BYTES<frames*slot) --frames;
    uint64_t table=total-frames, base=0;
    if(!bp_carve(&plan,(unsigned)table,&base)) {
        /* No span holds the whole table: use the largest one and keep
           only the frames it can describe. */
        unsigned largest=0;
        for(unsigned i=0;i<plan.used;i++)
            if(plan.span[i].count>largest) largest=plan.span[i].count;
        table=largest;
        frames=table*FP_BYTES/slot;
        if(frames>total-table) frames=total-table;
        if(!table || !bp_carve(&plan,(unsigned)table,&base)) return 0;
    }
    if(frames<min || !bp_trim(&plan,(unsigned)frames)) return 0;
    descriptors=(fp_run *)(uintptr_t)base;
    descriptor_slots=(unsigned)(table*FP_BYTES/slot);
    return 1;
}
#endif
int frame_seed_init(const eidolon_handoff *h) {
#if defined(EIDOLON_FRAME_SPREAD_TEST) || defined(EIDOLON_RT_SPREAD_TEST)
    const unsigned chunk=256,gap=16;
#else
    const unsigned chunk=0,gap=0;
#endif
#if defined(EIDOLON_NATIVE_BROKER)
    const unsigned minimum=FP_INTEGRATED_FRAMES;
#elif defined(EIDOLON_RT_DEMAND)
#ifdef EIDOLON_PKG_CODECS
    const unsigned minimum=FP_MAX_FRAMES;
#else
    const unsigned minimum=FP_NATIVE_POOL_FRAMES;
#endif
#else
    const unsigned minimum=FP_CAPACITY;
#endif
    if(pool.frames) return 0;
#ifdef FRAME_SEED_ALL
    (void)chunk; (void)gap;
    if(!bp_select_all(h,minimum,FP_FRAMES_MAX,&plan) || !carve_descriptors(minimum)) return 0;
#else
    if(!bp_select(h,minimum,chunk,gap,&plan)) return 0;
#endif
    const unsigned frames=plan.pages;
    if(!fp_init_spans(&pool,descriptors,frames,descriptor_slots,resolve,&plan,
                      FRAME_SEED_RECOVERY_FRAMES,FRAME_SEED_RECOVERY_OWNER)) return 0;
#if defined(EIDOLON_BROKER_CLIENT_LEASES) || defined(EIDOLON_NVME_FRAME_LEASES)
#ifdef EIDOLON_RT_DEMAND
    /* Whatever the fixed accounts and the recovery reserve leave is the
       native programs' to share. */
    const unsigned fixed_accounts=FRAME_SEED_RECOVERY_FRAMES
#ifdef EIDOLON_NVME_FRAME_LEASES
        +FRAME_SEED_NVME_FRAMES
#endif
#ifdef EIDOLON_PKG_CODECS
        +FP_NATIVE_CODEC_FRAMES
#endif
#ifdef EIDOLON_NATIVE_BROKER
        +2*FP_NATIVE_BROKER_SLOT_FRAMES
#endif
        ;
    if(frames<fixed_accounts+FP_CAPACITY+FP_NATIVE_FIXED_FRAMES+FP_NATIVE_LEAF_FRAMES) return 0;
    const unsigned native=frames-fixed_accounts;
#endif
    const fp_budget budgets[]={
#if defined(EIDOLON_NATIVE_BROKER)
        {FRAME_SEED_BROKER_BASE+3,FP_NATIVE_BROKER_SLOT_FRAMES,FP_NATIVE_BROKER_SLOT_FRAMES,0},
        {FRAME_SEED_BROKER_BASE+4,FP_NATIVE_BROKER_SLOT_FRAMES,FP_NATIVE_BROKER_SLOT_FRAMES,0},
#elif defined(EIDOLON_BROKER_CLIENT_LEASES)
        {1,6,6,0},{2,6,6,0},{3,6,6,0},{4,6,6,0},
#endif
#ifdef EIDOLON_RT_DEMAND
#ifdef EIDOLON_LAUNCH
        {FRAME_SEED_NATIVE_PARENT,native,0,0},
        /* Recordings take free frames up to a quarter of the pool, at
           most 64 MiB; they reserve none, so programs keep every frame
           nobody has taken. */
        {FRAME_SEED_RECORD_PARENT,native/4<16384?native/4:16384,0,0},
#else
        {FRAME_SEED_NATIVE_PARENT,native,native,0},
#endif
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
       pool.frames>descriptor_slots) return 0;
    return fp_summarize(&pool,sum,rows,max);
}
unsigned frame_seed_span(unsigned index) {
    unsigned span=0;
    (void)bp_address(&plan,index,&span);
    return span;
}
int frame_seed_index(uint64_t physical,unsigned *index) {
    return pool.frames && index && bp_index(&plan,physical,index);
}
