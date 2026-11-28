#include "broker.h"
#include "frame_seed.h"
#include "../src/handoff.h"
#include "../src/serial.h"

extern const uint8_t gu_blob_start[],gu_blob_end[];
int b_frame_step(b_task *,uint64_t,uint8_t *,fp_pool *,fp_lease,unsigned);
int b_frame_loan_step(b_task *,uint64_t,uint8_t *,fp_pool *,fp_lease,unsigned,fp_lease,uint64_t);
static fp_pool pool,tree;
static _Alignas(FP_BYTES) uint8_t pool_bytes[FP_FRAMES][FP_BYTES],tree_bytes[FP_FRAMES][FP_BYTES];
static b_task sandbox[2];
static _Alignas(FP_BYTES) uint8_t rx[FP_BYTES];
static void require(int pass,const char *step) {
    if(pass) return;
    serial_write("EIDOLON_FRAME_FAIL "); serial_write(step); serial_write("\n");
    eidolon_park();
}
static int step(unsigned lane,fp_lease l,unsigned fill) {
    return b_frame_step(&sandbox[lane],(uint64_t)lane+1,rx,&pool,l,fill);
}
static int page_filled(const fp_pool *p,fp_lease l,uint8_t byte) {
    for(unsigned i=0;i<FP_BYTES;i++) if(fp_physical(p,l.index)[i]!=byte) return 0;
    return 1;
}
static int filled(fp_lease l,uint8_t byte) { return page_filled(&pool,l,byte); }
static void loan_workload(void) {
    fp_init(&tree,tree_bytes);
    for(unsigned i=0;i<2;i++) b_start(&sandbox[i]);
    const fp_budget budgets[]={{1,1,1,0},{2,1,1,0}};
    fp_lease input={0},output={0},next={0};
    fp_usage sender,receiver;
    require(fp_configure(&tree,budgets,2) && fp_take(&tree,1,&input) &&
            fp_take(&tree,2,&output),"loan allocations");
    require(b_frame_step(&sandbox[0],1,rx,&tree,input,0xa7)==0,"loan input initialization");
    uint64_t token=fp_loan_grant(&tree,input,2);
    require(token && !fp_map(&tree,input) && !fp_dma_pin(&tree,input) &&
            !fp_retire(&tree,input) && !fp_scrub(&tree,FP_FRAMES),"loan pins stable input");
    require(fp_usage_read(&tree,1,&sender) && sender.owned==1 && sender.subtree_used==1 &&
            fp_usage_read(&tree,2,&receiver) && receiver.owned==1 && receiver.subtree_used==1,
            "loan does not transfer or duplicate charge");
    for(unsigned i=1;i<=2;i++) {
        require(b_frame_loan_step(&sandbox[1],2,rx,&tree,output,i,input,token)==0xa7 &&
                page_filled(&tree,input,0xa7) && page_filled(&tree,output,0xa7^i),
                "ring 3 read and separate output");
    }
    require(fp_loan_revoke(&tree,input,token) && !fp_loan_map(&tree,input,2,token) &&
            fp_retire(&tree,input) && !fp_take(&tree,1,&next) && fp_scrub(&tree,1)==1 &&
            fp_take(&tree,1,&next) && next.index==input.index && next.serial!=input.serial &&
            page_filled(&tree,next,0) && page_filled(&tree,output,0xa5),"revocation and scrubbed reuse");
    serial_write("EIDOLON_FRAME_LOAN read-only input and separate output; revoked before reuse\n");
}
static void delegation(void) {
    fp_init(&tree,tree_bytes);
    const fp_budget budgets[]={{10,6,6,0},{1,4,3,10},{2,3,2,10},{20,2,2,0}};
    fp_lease a[3],b[2],parent[4],other[2],out={0};
    fp_usage u;
    require(fp_configure(&tree,budgets,4) && fp_take_many(&tree,1,3,a),"delegate A");
    require(!fp_take(&tree,1,&out) && !out.serial && tree.sequence==3,"fourth request");
    require(fp_take_many(&tree,2,2,b) && fp_take(&tree,10,parent) &&
            fp_take_many(&tree,20,2,other),"honor remaining reservations");
    require(tree.sequence==FP_FRAMES &&
            fp_usage_read(&tree,10,&u) && u.reserve==1 && u.owned==1 &&
            u.delegated==5 && u.subtree_used==6,"subtree usage");
    require(b_frame_step(&sandbox[0],1,rx,&tree,a[0],0x61)==0 &&
            b_frame_step(&sandbox[1],2,rx,&tree,b[0],0x62)==0,"child page use");
    uint64_t dma=fp_dma_pin(&tree,a[0]);
    b_start(&sandbox[0]);
    require(dma && fp_retire(&tree,a[0]) && fp_retire(&tree,a[1]) &&
            fp_retire(&tree,a[2]) && fp_close_budget(&tree,1),"retire child");
    require(fp_scrub(&tree,2)==2 && !fp_take(&tree,10,&out) &&
            fp_usage_read(&tree,10,&u) && u.delegated==5 && u.subtree_used==4,
            "retained reservation while child charged");
    require(fp_dma_done(&tree,a[0],dma) && !fp_take(&tree,10,&out) &&
            fp_scrub(&tree,1)==1,"return only after final scrub");
    require(fp_usage_read(&tree,10,&u) && u.reserve==4 && u.delegated==2 &&
            fp_take_many(&tree,10,3,parent+1) && !fp_take(&tree,10,&out) &&
            !fp_close_budget(&tree,1),"parent capacity returned once");
    require(fp_usage_read(&tree,20,&u) && u.subtree_used==2 &&
            b_frame_step(&sandbox[1],2,rx,&tree,b[0],0x63)==0x62,"peer and unrelated intact");
    serial_write("EIDOLON_FRAME_DELEGATION atomic promises and scrubbed return\n");
}
static fp_lease big[FP_CAPACITY],rescue[FRAME_SEED_RECOVERY_FRAMES];

static void exact_reclaim(void) {
    fp_init(&tree,tree_bytes);
    const fp_budget budgets[]={{1,1,1,0},{2,1,1,0}};
    fp_lease a={0},b={0},fresh={0};
    fp_usage u;
    require(fp_configure(&tree,budgets,2) && fp_take(&tree,1,&a) && fp_take(&tree,2,&b),
            "exact lease budgets");
    require(b_frame_step(&sandbox[0],1,rx,&tree,a,0x7c)==0 &&
            b_frame_step(&sandbox[1],2,rx,&tree,b,0x3d)==0,
            "exact lease isolated workloads");
    require(fp_retire(&tree,a) && fp_retire(&tree,b) && fp_scrub_lease(&tree,b) &&
            fp_usage_read(&tree,1,&u) && u.dirty==1 && page_filled(&tree,a,0x7c),
            "exact lease leaves peer untouched");
    require(fp_take(&tree,2,&fresh) && fresh.index==b.index && page_filled(&tree,fresh,0) &&
            !fp_scrub_lease(&tree,b) && fp_scrub_lease(&tree,a),
            "exact lease zeroed return and stale refusal");
    serial_write("EIDOLON_FRAME_EXACT_RECLAIM owner-specific scrub and isolated reuse\n");
}

static void batch_reclaim(void) {
    fp_init(&tree,tree_bytes);
    const fp_budget budgets[]={{1,1,1,0},{2,2,2,0}};
    fp_lease peer={0}, group[2]={{0}}, next[2]={{0}};
    require(fp_configure(&tree,budgets,2) && fp_take(&tree,1,&peer) &&
            fp_take_many(&tree,2,2,group),"batch lease budgets");
    require(b_frame_step(&sandbox[0],1,rx,&tree,peer,0x52)==0 &&
            b_frame_step(&sandbox[1],2,rx,&tree,group[0],0x64)==0 &&
            b_frame_step(&sandbox[1],2,rx,&tree,group[1],0x65)==0,
            "batch isolated workloads");
    uint64_t pin=fp_dma_pin(&tree,group[1]);
    require(pin && fp_retire(&tree,peer) && fp_retire(&tree,group[0]) &&
            fp_retire(&tree,group[1]) && !fp_scrub_many(&tree,2,group,2) &&
            page_filled(&tree,group[0],0x64) && page_filled(&tree,group[1],0x65),
            "batch refuses without touching any frame");
    require(fp_dma_done(&tree,group[1],pin) && fp_scrub_many(&tree,2,group,2) &&
            page_filled(&tree,peer,0x52) && fp_take_many(&tree,2,2,next) &&
            next[0].index==group[0].index && next[1].index==group[1].index &&
            page_filled(&tree,next[0],0) && page_filled(&tree,next[1],0),
            "batch only returns requested frames after completion");
    serial_write("EIDOLON_FRAME_BATCH_RECLAIM all or nothing, isolated and zeroed\n");
}

static void child_admission(void) {
    fp_init(&tree,tree_bytes);
    const fp_budget parents[]={{10,5,4,0},{20,3,2,0}};
    fp_lease holder[3],job[4],none={0};
    uint64_t id=0,previous=0;
    fp_usage u;
    require(fp_configure(&tree,parents,2) && fp_take_many(&tree,10,3,holder),
            "child fixture setup");
    require(!fp_open_incarnation(&tree,10,4,4,1,&id,&none) &&
            !id && !none.serial && tree.sequence==3 && tree.budget_count==2 &&
            fp_usage_read(&tree,10,&u) && u.owned==3 && u.reserve==4 && !u.delegated,
            "child reservation refusal atomic");
    for(unsigned i=0;i<3;i++) require(fp_retire(&tree,holder[i]),"retire pressure frames");
    require(fp_scrub_many(&tree,10,holder,3),"remove child fixture pressure");
    for(unsigned cycle=0;cycle<100;cycle++) {
        require(fp_open_incarnation(&tree,10,4,4,2,&id,job) && id>previous &&
                fp_take_many(&tree,id,2,job+2) && !fp_take(&tree,id,&none),
                "child fresh identity and full promise");
        uint8_t *page=fp_map(&tree,job[0]);
        require(page && page_filled(&tree,job[0],0),"child first frame zeroed");
        page[0]=0x3c;
        require(fp_unmapped(&tree,job[0]),"child work complete");
        for(unsigned i=0;i<4;i++) require(fp_retire(&tree,job[i]),"retire child frames");
        require(fp_close_budget(&tree,id) && !fp_drop_incarnation(&tree,id) &&
                fp_scrub_many(&tree,id,job,4) && fp_drop_incarnation(&tree,id) &&
                fp_usage_read(&tree,10,&u) && !u.subtree_used && u.reserve==4 &&
                !u.delegated && tree.budget_count==2,
                "child slot and backing returned after scrub");
        previous=id;
    }
    serial_write("EIDOLON_FRAME_CHILD_ADMISSION 100 allocator cycles; pressure refusal and scrubbed return\n");
}

static void real_backing(void) {
    fp_pool *p=frame_seed_pool();
    const unsigned capacity=FP_CAPACITY-FRAME_SEED_RECOVERY_FRAMES;
    const fp_budget budget[]={{10,capacity,capacity,0},{1,capacity,capacity-1,10},{2,1,1,10}};
    fp_lease a={0},b={0},next={0};
    fp_usage usage;
    require(p && fp_configure(p,budget,3) && fp_take_many(p,1,capacity-1,big) &&
            fp_take(p,2,&b) && !fp_take(p,1,&next) && !fp_take(p,10,&next),
            "real allocator exhaustion");
    a=big[0];
    require(p->used<34 && fp_usage_read(p,10,&usage) && usage.subtree_used==capacity,
            "scale accounting across shared descriptors");
    unsigned gaps=0;
    for(unsigned i=1;i<capacity-1;i++)
        gaps+=(uintptr_t)fp_physical(p,big[i-1].index)+FP_BYTES!=(uintptr_t)fp_physical(p,big[i].index);
    require(gaps>=16,"forced physical fragmentation");
    require(b_frame_step(&sandbox[0],1,rx,p,big[0],0x37)==0 &&
            b_frame_step(&sandbox[0],1,rx,p,big[256],0x38)==0 &&
            b_frame_step(&sandbox[1],2,rx,p,b,0x39)==0,"actual scattered guest mappings");
    uint64_t dma=fp_dma_pin(p,a);
    require(dma && fp_retire(p,a) && !fp_scrub(p,1),"modeled pin withheld");
    require(fp_take_many(p,FRAME_SEED_RECOVERY_OWNER,FRAME_SEED_RECOVERY_FRAMES,rescue) &&
            !fp_take(p,FRAME_SEED_RECOVERY_OWNER,&next),"protected physical and descriptor reserve");
    /* A recovery worker can use its frame while ordinary allocation is
       exhausted and a device grant is still outstanding. */
    require(b_frame_step(&sandbox[0],FRAME_SEED_RECOVERY_OWNER,rx,p,rescue[0],0x28)==0 &&
            fp_retire(p,big[1]) && fp_scrub(p,1)==1 && fp_take(p,1,&next) &&
            next.index==big[1].index && page_filled(p,next,0),"recover under exhaustion");
    require(fp_dma_done(p,a,dma) && fp_scrub(p,1)==1 && fp_take(p,1,&next) &&
            next.index==a.index && page_filled(p,next,0) && page_filled(p,b,0x39),
            "return quarantined frame only after completion and scrub");
    serial_write("EIDOLON_FRAME_SCALE 5120 firmware frames; protected recovery and scattered backing\n");
}
_Noreturn void b_run(efs_device dev,const uint8_t id[16]) {
    (void)dev; (void)id;
    size_t size=(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start;
    require(size && size<=sizeof(rx),"payload");
    for(size_t i=0;i<size;i++) rx[i]=gu_blob_start[i];
    fp_init(&pool,pool_bytes);
    serial_write("EIDOLON_GUEST_READY x64 frame pool\n");
    for(unsigned i=0;i<2;i++) b_start(&sandbox[i]);
    fp_lease a[3],b[FP_FRAMES-3],next;
    const fp_budget budgets[]={{1,4,3,0},{2,8,3,0}};
    fp_lease rejected[FP_FRAMES]={{0}};
    fp_usage usage;
    require(fp_configure(&pool,budgets,2),"configure budgets");
    require(!fp_take_many(&pool,2,6,rejected),"A reservation protected");
    require(!fp_take_many(&pool,1,5,rejected),"A limit enforced");
    require(!pool.sequence && !rejected[0].serial &&
            fp_usage_read(&pool,1,&usage) && usage.reserve==3 && !usage.owned,
            "refusal has no charge");
    require(fp_take_many(&pool,2,FP_FRAMES-3,b),"allocate B");
    require(fp_take_many(&pool,1,3,a),"allocate A from reservation");
    require(!fp_close_budget(&pool,1),"live account cannot close");
    serial_write("EIDOLON_FRAME_BUDGET atomic refusal and backed reservation\n");
    require(!fp_take(&pool,2,&next),"exhaustion");
    require(step(1,a[0],0)==-1,"owner binding");
    require(step(0,a[0],0xa7)==0 && filled(a[0],0xa7),"A input");
    require(step(0,a[1],0x5a)==0 && filled(a[1],0x5a),"A DMA input");
    uint64_t dma=fp_dma_pin(&pool,a[1]);
    require(dma!=0,"modeled DMA grant");
    require(step(1,b[0],0xb7)==0 && filled(b[0],0xb7),"B input");
    serial_write("EIDOLON_FRAME_EXHAUSTED resident still running\n");

    /* A has returned to the resident on a trap. Each transient CPU
       mapping is gone. Stop this instance before retiring its grants. */
    b_start(&sandbox[0]);
    for(unsigned i=0;i<3;i++) require(fp_retire(&pool,a[i]),"retire A");
    require(fp_close_budget(&pool,1) && fp_usage_read(&pool,1,&usage) &&
            !usage.reserve && !usage.owned && usage.dirty==2 && usage.quarantined==1,
            "closed account retains charges");
    fp_record state;
    require(fp_info(&pool,a[1],&state) && state.owner==1 &&
            state.state==FP_QUARANTINE,"DMA ownership");
    require(!fp_take(&pool,2,&next),"dirty and DMA withheld");
    require(!fp_dma_done(&pool,a[1],dma+1),"wrong DMA receipt");
    require(fp_scrub(&pool,1)==1 && fp_take(&pool,2,&next) &&
            next.index==a[0].index && next.serial!=a[0].serial && filled(next,0) &&
            fp_usage_read(&pool,1,&usage) && usage.dirty==1 && usage.quarantined==1,
            "bounded scrub");
    require(step(1,next,0x22)==0 && filled(next,0x22),"B reuse");
    require(!fp_map(&pool,a[0]),"old owner handle");
    require(fp_scrub(&pool,FP_FRAMES)==1 && fp_take(&pool,2,&next) &&
            next.index==a[2].index && filled(next,0),"second ordinary frame");
    require(!fp_take(&pool,2,&next) && filled(a[1],0x5a),"DMA still retained");
    require(step(1,b[0],0x23)==0xb7 && filled(b[0],0x23),"peer survived");
    serial_write("EIDOLON_FRAME_RECLAIMED CPU unmapped and zeroed; DMA retained\n");

    require(fp_dma_done(&pool,a[1],dma) && !fp_dma_done(&pool,a[1],dma)
            && !fp_take(&pool,2,&next),"matching DMA receipt still needs scrub");
    require(fp_scrub(&pool,1)==1 && fp_take(&pool,2,&next) &&
            next.index==a[1].index && filled(next,0),"DMA reuse after scrub");
    require(fp_usage_read(&pool,1,&usage) && !usage.dirty && !usage.quarantined &&
            fp_usage_read(&pool,2,&usage) && usage.owned==FP_FRAMES &&
            !fp_take(&pool,1,&rejected[0]),"final accounting");
    require(step(1,next,0x24)==0 && filled(next,0x24),"DMA frame CPU reuse");
    delegation();
    loan_workload();
    exact_reclaim();
    batch_reclaim();
    child_admission();
    real_backing();
    serial_write("EIDOLON_FRAME_DONE two ring-3 tasks; modeled DMA retirement\n");
    eidolon_park();
}
