#include "../guest/frame_pool.h"
#include <assert.h>
#include <stdio.h>

static fp_pool pool;
static _Alignas(FP_BYTES) uint8_t pool_bytes[FP_FRAMES][FP_BYTES];
static void check_delegation(void) {
    fp_init(&pool,pool_bytes);
    const fp_budget too_much[]={{10,4,3,0},{1,4,2,10},{2,4,2,10}};
    const fp_budget missing[]={{10,4,3,0},{1,4,2,20}};
    const fp_budget above_parent[]={{10,4,3,0},{1,5,2,10}};
    const fp_budget budget[]={{10,4,4,0},{1,4,3,10},{2,4,2,1},{20,4,1,0}};
    assert(!fp_configure(&pool,too_much,3) && !fp_configure(&pool,missing,2) &&
           !fp_configure(&pool,above_parent,2) && !pool.budget_count);
    assert(fp_configure(&pool,budget,4));
    fp_lease a[3],mid,root,other;
    fp_usage u;
    assert(!fp_take_many(&pool,2,3,a) && !pool.sequence); /* ancestor, not pool cap */
    assert(fp_take_many(&pool,2,2,a) && fp_take(&pool,1,&mid)
           && fp_take(&pool,10,&root) && fp_take(&pool,20,&other));
    assert(fp_usage_read(&pool,10,&u) && u.subtree_used==4 && u.owned==1 && u.delegated==3);
    assert(fp_usage_read(&pool,1,&u) && u.subtree_used==3 && u.owned==1 && u.delegated==2);
    assert(fp_retire(&pool,mid) && !fp_close_budget(&pool,1));
    assert(fp_retire(&pool,a[0]) && fp_retire(&pool,a[1]) && fp_close_budget(&pool,2));
    assert(!fp_close_budget(&pool,1) && fp_scrub(&pool,FP_FRAMES)==3 &&
           fp_close_budget(&pool,1) && !fp_close_budget(&pool,2));
    assert(fp_usage_read(&pool,10,&u) && u.subtree_used==1 && u.delegated==0 && u.reserve==4);
    assert(fp_take_many(&pool,10,3,a) && !fp_take(&pool,10,&mid));
    printf("Frame pool host: delegated ancestry limits, accounting and child drain PASS\n");
}
static void check_budgets(void) {
    fp_init(&pool,pool_bytes);
    const fp_budget invalid[]={{10,8,5,0},{20,8,4,0}};
    const fp_budget duplicate[]={{10,8,1,0},{10,8,1,0}};
    const fp_budget valid[]={{10,4,3,0},{20,8,2,0}};
    assert(!fp_configure(&pool,invalid,2) && !fp_configure(&pool,duplicate,2));
    assert(!pool.budget_count && fp_configure(&pool,valid,2));
    fp_lease a[4],b[FP_FRAMES],out[FP_FRAMES];
    for(unsigned i=0;i<FP_FRAMES;i++) out[i]=(fp_lease){i,90,91};
    assert(!fp_take_many(&pool,20,6,out) && !fp_take_many(&pool,10,5,out) &&
           !fp_take_many(&pool,30,1,out) && !fp_take_many(&pool,10,0,out));
    assert(!pool.sequence);
    for(unsigned i=0;i<FP_FRAMES;i++)
        assert(out[i].index==i && out[i].owner==90 && out[i].serial==91);
    assert(fp_take_many(&pool,20,5,b) && fp_take_many(&pool,10,3,a));
    assert(!fp_close_budget(&pool,10) && !fp_configure(&pool,valid,2));
    uint64_t dma=fp_dma_pin(&pool,a[0]);
    assert(dma && fp_retire(&pool,a[0]) && fp_retire(&pool,a[1]) &&
           fp_retire(&pool,a[2]));
    fp_usage u;
    assert(fp_usage_read(&pool,10,&u) && u.reserve==3 && u.limit==4 &&
           !u.owned && u.dirty==2 && u.quarantined==1);
    /* Scrub alone doesn't give anyone else a live owner's reserved page. */
    assert(fp_scrub(&pool,1)==1 && !fp_take(&pool,20,out) &&
           fp_take(&pool,10,&a[3]));
    assert(fp_retire(&pool,a[3]) && fp_close_budget(&pool,10));
    assert(!fp_take(&pool,20,out) && fp_scrub(&pool,2)==2 &&
           fp_take_many(&pool,20,2,&b[5]));
    assert(fp_usage_read(&pool,10,&u) && !u.reserve && !u.dirty &&
           u.quarantined==1 && !fp_take(&pool,20,out));
    assert(fp_dma_done(&pool,a[0],dma) && fp_scrub(&pool,1)==1);
    assert(fp_take(&pool,20,&b[7]) && !fp_take(&pool,10,out));
    assert(fp_usage_read(&pool,20,&u) && u.owned==FP_FRAMES);

    /* Compare initial batch admission against the capacity inequality
       for every feasible pair of reservations and every request size. */
    for(unsigned first=0;first<=FP_FRAMES;first++)
        for(unsigned second=0;second<=FP_FRAMES-first;second++)
            for(unsigned n=1;n<=FP_FRAMES;n++) {
                const fp_budget sweep[]={{10,FP_FRAMES,first,0},{20,FP_FRAMES,second,0}};
                fp_init(&pool,pool_bytes);
                assert(fp_configure(&pool,sweep,2));
                int granted=fp_take_many(&pool,20,n,b);
                assert(granted==(n+first<=FP_FRAMES));
                assert(pool.sequence==(granted?n:0));
                assert(fp_usage_read(&pool,20,&u) && u.owned==(granted?n:0));
                if(first) assert(fp_take_many(&pool,10,first,out));
            }
    printf("Frame pool host: 360 reservation configurations/requests, declined batches and retained charges PASS\n");
}
static void check_loans(void) {
    const fp_budget budgets[]={{10,4,1,0},{20,4,1,0},{30,1,0,0}};
    fp_lease source,output,next;
    fp_usage usage;
    fp_init(&pool,pool_bytes);
    assert(fp_configure(&pool,budgets,3) && fp_take(&pool,10,&source) &&
           fp_take(&pool,20,&output) && fp_close_budget(&pool,30));
    uint8_t *write=fp_map(&pool,source);
    assert(write && !fp_loan_grant(&pool,source,20));
    for(unsigned i=0;i<FP_BYTES;i++) write[i]=(uint8_t)(i^(i>>8));
    assert(fp_unmapped(&pool,source));
    write=0;
    assert(!fp_loan_grant(&pool,source,0) && !fp_loan_grant(&pool,source,10) &&
           !fp_loan_grant(&pool,source,30) && !fp_loan_grant(&pool,source,40) &&
           !pool.loan_sequence);
    uint64_t dma=fp_dma_pin(&pool,source);
    assert(dma && !fp_loan_grant(&pool,source,20) && fp_dma_done(&pool,source,dma));
    uint64_t old=0;
    for(unsigned i=1;i<=4096;i++) {
        uint64_t token=fp_loan_grant(&pool,source,20);
        assert(token==i && !fp_loan_grant(&pool,source,20) && !fp_map(&pool,source) &&
               !fp_dma_pin(&pool,source) && !fp_retire(&pool,source));
        assert(!fp_loan_map(&pool,source,10,token) && !fp_loan_map(&pool,source,20,old) &&
               !fp_loan_map(&pool,output,20,token));
        const uint8_t *read=fp_loan_map(&pool,source,20,token);
        assert(read && !fp_loan_map(&pool,source,20,token) &&
               !fp_loan_revoke(&pool,source,token) && !fp_loan_unmapped(&pool,source,10,token));
        write=fp_map(&pool,output);
        assert(write && write!=read);
        for(unsigned j=0;j<FP_BYTES;j++) {
            assert(read[j]==(uint8_t)(j^(j>>8)));
            write[j]=read[j]^0x5a;
        }
        read=0;
        write=0;
        assert(fp_unmapped(&pool,output) && fp_loan_unmapped(&pool,source,20,token) &&
               !fp_loan_unmapped(&pool,source,20,token));
        assert(!fp_map(&pool,source) && !fp_dma_pin(&pool,source) && !fp_retire(&pool,source));
        assert(fp_usage_read(&pool,10,&usage) && usage.owned==1 && usage.subtree_used==1 &&
               fp_usage_read(&pool,20,&usage) && usage.owned==1 && usage.subtree_used==1);
        assert(fp_loan_revoke(&pool,source,token) && !fp_loan_revoke(&pool,source,token));
        old=token;
    }
    assert(fp_retire(&pool,output));
    uint64_t token=fp_loan_grant(&pool,source,20);
    assert(token && !fp_close_budget(&pool,20) && fp_loan_revoke(&pool,source,token) &&
           fp_close_budget(&pool,20) && !fp_loan_grant(&pool,source,20));
    assert(fp_retire(&pool,source) && fp_scrub(&pool,1)==1 && fp_take(&pool,10,&next) &&
           source.index==next.index && source.serial!=next.serial);
    assert(!fp_loan_map(&pool,source,20,token) && !fp_loan_map(&pool,next,20,token));
    fp_init(&pool,pool_bytes);
    assert(fp_take(&pool,10,&source));
    pool.loan_sequence=UINT64_MAX;
    fp_record state;
    assert(!fp_loan_grant(&pool,source,20) && fp_info(&pool,source,&state) && !state.loan &&
           fp_retire(&pool,source));
    printf("Frame pool host: 4096 read-only loan cycles; alias exclusion, stale tokens, owner accounting, retirement PASS\n");
}
static void exact_reclaim(void) {
    fp_init(&pool,pool_bytes);
    const fp_budget b[]={{10,3,2,0},{20,3,2,0}};
    fp_lease peer[2],own[3],next;
    assert(fp_configure(&pool,b,2) && fp_take_many(&pool,10,2,peer) &&
           fp_take_many(&pool,20,3,own));
    assert(peer[0].index<own[0].index);
    uint8_t *a=fp_map(&pool,peer[0]);
    uint8_t *v=fp_map(&pool,own[1]);
    assert(a && v && !fp_scrub_lease(&pool,own[1]));
    a[0]=0x14; v[0]=0x56; v[FP_BYTES-1]=0x78;
    assert(fp_unmapped(&pool,peer[0]) && fp_retire(&pool,peer[0]));
    assert(fp_unmapped(&pool,own[1]));
    uint64_t dma=fp_dma_pin(&pool,own[2]);
    assert(dma && fp_retire(&pool,own[2]) && !fp_scrub_lease(&pool,own[2]));
    assert(fp_retire(&pool,own[0]) && fp_retire(&pool,own[1]));
    fp_lease wrong=own[1];
    wrong.owner=10;
    assert(!fp_scrub_lease(&pool,wrong) && fp_scrub_lease(&pool,own[1]));
    assert(fp_physical(&pool,peer[0].index)[0]==0x14 &&
           fp_physical(&pool,own[1].index)[0]==0 &&
           fp_physical(&pool,own[1].index)[FP_BYTES-1]==0);
    fp_usage u;
    assert(fp_usage_read(&pool,10,&u) && u.dirty==1 && u.owned==1);
    assert(fp_usage_read(&pool,20,&u) && u.dirty==1 && u.quarantined==1);
    assert(fp_take(&pool,20,&next) && next.index==own[1].index &&
           !fp_scrub_lease(&pool,own[1]));
    assert(fp_dma_done(&pool,own[2],dma) && fp_scrub_lease(&pool,own[2]) &&
           !fp_scrub_lease(&pool,own[2]));
    assert(fp_scrub_lease(&pool,peer[0]) && fp_scrub_lease(&pool,own[0]));
    puts("Frame pool host: exact lease reclaim preserves other owners and neighboring dirty frames PASS");
}
static void batch_reclaim(void) {
    fp_init(&pool,pool_bytes);
    const fp_budget budgets[]={{10,1,1,0},{20,5,5,0}};
    fp_lease own[5],peer,next[3];
    assert(fp_configure(&pool,budgets,2) && fp_take(&pool,10,&peer) &&
           fp_take_many(&pool,20,5,own));
    for(unsigned i=0;i<5;i++) {
        uint8_t *v=fp_map(&pool,own[i]);
        assert(v);
        v[0]=(uint8_t)(i+10);
        v[FP_BYTES-1]=42;
        assert(fp_unmapped(&pool,own[i]));
    }
    assert(fp_retire(&pool,peer));
    uint64_t pin=fp_dma_pin(&pool,own[4]);
    assert(pin);
    for(unsigned i=0;i<5;i++) assert(fp_retire(&pool,own[i]));
    fp_lease group[]={own[0],own[1],own[4]};
    unsigned used=pool.used;
    uint64_t sequence=pool.sequence;
    assert(!fp_scrub_many(&pool,20,group,3) && pool.used==used && pool.sequence==sequence);
    assert(fp_physical(&pool,own[0].index)[0]==10 && fp_physical(&pool,own[1].index)[FP_BYTES-1]==42);
    assert(fp_dma_done(&pool,own[4],pin));
    fp_lease duplicate[]={own[0],own[0]}, reversed[]={own[4],own[0]}, foreign[]={peer,own[0]};
    fp_lease stale[]={own[0],own[1],own[4]};
    ++stale[2].serial;
    assert(!fp_scrub_many(&pool,20,group,0) && !fp_scrub_many(&pool,20,duplicate,2) &&
           !fp_scrub_many(&pool,20,reversed,2) && !fp_scrub_many(&pool,20,foreign,2) &&
           !fp_scrub_many(&pool,20,stale,3));
    assert(fp_physical(&pool,own[0].index)[0]==10 && fp_physical(&pool,own[1].index)[FP_BYTES-1]==42);
    assert(fp_scrub_many(&pool,20,group,3) && !fp_scrub_many(&pool,20,group,3));
    fp_usage u;
    assert(fp_usage_read(&pool,10,&u) && u.dirty==1);
    assert(fp_usage_read(&pool,20,&u) && u.dirty==2 && u.quarantined==0 &&
           fp_physical(&pool,own[2].index)[0]==12 && fp_physical(&pool,own[3].index)[0]==13);
    assert(fp_take_many(&pool,20,3,next));
    for(unsigned i=0;i<3;i++) {
        assert(next[i].index==group[i].index && next[i].serial!=group[i].serial);
        const uint8_t *v=fp_physical(&pool,next[i].index);
        for(unsigned j=0;j<FP_BYTES;j++) assert(!v[j]);
    }
    puts("Frame pool host: batch reclaim is atomic, owner-scoped and preserves unlisted frames PASS");
}
static void renewal(void) {
    fp_init(&pool,pool_bytes);
    fp_budget root={10,FP_FRAMES,FP_FRAMES,0};
    fp_lease old,next;
    assert(fp_configure(&pool,&root,1) && fp_take(&pool,10,&old));
    assert(!fp_renew_root(&pool,10,11));
    uint64_t token=fp_dma_pin(&pool,old);
    assert(token && fp_retire(&pool,old) && fp_close_budget(&pool,10));
    assert(!fp_renew_root(&pool,10,11) && fp_dma_done(&pool,old,token) &&
           !fp_renew_root(&pool,10,11));
    assert(fp_scrub(&pool,1)==1 && !fp_renew_root(&pool,10,9) && fp_renew_root(&pool,10,11));
    fp_usage u;
    assert(!fp_take(&pool,10,&next) && fp_usage_read(&pool,11,&u) &&
           u.reserve==FP_FRAMES && !u.subtree_used && fp_take(&pool,11,&next) &&
           next.index==old.index && next.serial>old.serial && !fp_map(&pool,old));
    puts("Frame pool host: closed owner renewed only after quarantine completion and scrub PASS");
}
static void renewal_backing(void) {
    fp_init(&pool,pool_bytes);
    const fp_budget budgets[]={{10,4,4,0},{20,8,2,0},{30,1,1,0}};
    fp_lease held[6], fresh[4];
    assert(fp_configure(&pool,budgets,3) && fp_close_budget(&pool,10));
    assert(fp_take_many(&pool,20,6,held));
    assert(!fp_renew_root(&pool,10,11) && !fp_usage_read(&pool,11,&(fp_usage){0}));
    assert(fp_retire(&pool,held[4]) && fp_retire(&pool,held[5]));
    assert(!fp_renew_root(&pool,10,11)); /* retirement alone is not backing */
    assert(fp_scrub_many(&pool,20,held+4,2));
    assert(!fp_renew_root(&pool,10,11)); /* a peer is promised one of the four free frames */
    assert(fp_retire(&pool,held[3]) && fp_scrub_lease(&pool,held[3]));
    assert(fp_renew_root(&pool,10,11) && !fp_take(&pool,20,&fresh[0]));
    assert(fp_take_many(&pool,11,4,fresh) && fp_take(&pool,30,&held[0]));
    puts("Frame pool host: root renewal rechecks backing and preserves other reservations PASS");
}
static fp_run runs[FP_INTEGRATED_FRAMES];
/* Gap in otherwise linear host backing. */
static _Alignas(FP_BYTES) uint8_t large_bytes[FP_INTEGRATED_FRAMES+1][FP_BYTES];
static fp_lease whole[FP_CAPACITY];
static uint8_t *spread(const void *p,unsigned i) {
    (void)p;
    return large_bytes[i+(i>=FP_CAPACITY/2)];
}
static void scale(void) {
    const unsigned reserve=16, ordinary=FP_CAPACITY-reserve;
    const uint64_t recovery=UINT64_MAX;
    assert(!fp_init_spans(&pool,runs,FP_CAPACITY,FP_CAPACITY-1,spread,0,reserve,recovery));
    assert(fp_init_spans(&pool,runs,FP_CAPACITY,FP_CAPACITY,spread,0,reserve,recovery));
    const fp_budget budgets[]={{1,ordinary,ordinary,0},{2,ordinary,ordinary,1}};
    assert(pool.used==3 && fp_configure(&pool,budgets,2));
    for(unsigned i=0;i<FP_CAPACITY;i++) spread(0,i)[0]=0xaa;
    assert(fp_take_many(&pool,2,ordinary,whole));
    assert(!fp_take(&pool,2,&whole[ordinary]) && !fp_take(&pool,1,&whole[ordinary]) &&
           !whole[ordinary].serial && pool.sequence==ordinary);
    /* Force the exact worst case: every admitted frame diverges,
       then recovery needs all sixteen of its own data and metadata slots. */
    for(unsigned i=0;i<ordinary;i++) {
        uint8_t *page=fp_map(&pool,whole[i]);
        assert(page==spread(0,i) && !page[0]);
        page[0]=0x2a;
    }
    assert(fp_take_many(&pool,recovery,reserve,whole+ordinary));
    for(unsigned i=ordinary;i<FP_CAPACITY;i++) {
        uint8_t *page=fp_map(&pool,whole[i]);
        assert(page==spread(0,i) && !page[0]);
        page[0]=0x2b;
    }
    /* Mapped neighbours share a run; unmapping every other frame makes
       each one differ from both of its neighbours. */
    assert(pool.used<16);
    for(unsigned i=1;i<FP_CAPACITY;i+=2) assert(fp_unmapped(&pool,whole[i]));
    assert(pool.used==FP_CAPACITY);
    for(unsigned i=0;i<FP_CAPACITY;i++) {
        if(!(i&1)) {
            assert(!fp_retire(&pool,whole[i]));
            assert(fp_unmapped(&pool,whole[i]));
        }
        assert(fp_retire(&pool,whole[i]));
    }
    assert(pool.used==3 && fp_scrub(&pool,FP_CAPACITY)==FP_CAPACITY && pool.used==3);
    fp_usage u;
    assert(fp_usage_read(&pool,1,&u) && u.subtree_used==0);
    for(unsigned i=0;i<FP_CAPACITY;i++) assert(spread(0,i)[0]==0);
    puts("Frame pool host: 5120 fragmented frames, every descriptor split, recovery reserve granted under exhaustion, fully scrubbed PASS");
}
static uint8_t *incarnation_page(const void *ctx,unsigned index) {
    (void)ctx;
    return pool_bytes[index];
}
static void incarnation_admission(void) {
    const uint64_t parent=10, recovery=UINT64_MAX;
    const fp_budget roots[]={{parent,5,4,0},{20,3,2,0}};
    assert(fp_init_spans(&pool,pool.small,FP_FRAMES,FP_FRAMES,incarnation_page,0,1,recovery));
    assert(fp_configure(&pool,roots,2));
    fp_lease busy[3], fixed[2], peer, rescue, old={0};
    assert(fp_take_many(&pool,parent,3,busy) && fp_take(&pool,recovery,&rescue));
    uint8_t *sentinel=fp_map(&pool,rescue);
    assert(sentinel);
    sentinel[0]=0x58;
    uint64_t refused=99,seq=pool.sequence;
    fixed[0]=(fp_lease){2,88,99};
    assert(!fp_open_incarnation(&pool,parent,4,4,1,&refused,fixed));
    assert(refused==99 && fixed[0].owner==88 && fixed[0].serial==99 && fixed[0].index==2 &&
           pool.sequence==seq && !pool.incarnation_sequence && pool.budget_count==2);
    fp_usage u;
    assert(fp_usage_read(&pool,parent,&u) && u.subtree_used==3 && u.reserve==4 && !u.delegated);
    for(unsigned i=0;i<3;i++) assert(fp_retire(&pool,busy[i]));
    assert(fp_scrub_many(&pool,parent,busy,3));
    uint64_t last=0;
    for(unsigned cycle=0;cycle<100;cycle++) {
        uint64_t first,second;
        assert(fp_open_incarnation(&pool,parent,2,2,2,&first,fixed) && first>last);
        assert(!fp_info(&pool,old,&(fp_record){0}));
        uint8_t *page=fp_map(&pool,fixed[0]);
        assert(page && !page[0]);
        page[0]=0x6d;
        assert(fp_open_incarnation(&pool,parent,2,2,1,&second,&peer) && second>first);
        assert(!fp_open_incarnation(&pool,parent,1,1,1,&refused,busy));
        assert(fp_unmapped(&pool,fixed[0]) && fp_retire(&pool,fixed[0]) && fp_retire(&pool,fixed[1]));
        assert(fp_close_budget(&pool,first) && !fp_drop_incarnation(&pool,first));
        assert(fp_scrub_many(&pool,first,fixed,2));
        assert(fp_retire(&pool,peer) && fp_close_budget(&pool,second));
        assert(fp_drop_incarnation(&pool,first) && !fp_usage_read(&pool,first,&u));
        assert(!fp_take(&pool,second,busy) && !fp_drop_incarnation(&pool,second));
        assert(fp_scrub_lease(&pool,peer) && fp_drop_incarnation(&pool,second));
        assert(fp_usage_read(&pool,parent,&u) && !u.subtree_used && u.reserve==4 && !u.delegated &&
               sentinel[0]==0x58 && pool.budget_count==2);
        old=fixed[0]; last=second;
    }
    assert(fp_unmapped(&pool,rescue) && fp_retire(&pool,rescue) && fp_scrub_lease(&pool,rescue));
    puts("Frame pool host: atomic child admission, untouched recovery, 100 paired cycles and scrubbed reuse PASS");
}
static void nested_incarnations(void) {
    const uint64_t root=10,recovery=UINT64_MAX;
    const fp_budget budget={root,6,6,0};
    fp_lease a,b,c;
    fp_usage u;
    uint64_t parent,child,grandchild,refused=0;
    assert(fp_init_spans(&pool,pool.small,FP_FRAMES,FP_FRAMES,incarnation_page,0,1,recovery));
    assert(fp_configure(&pool,&budget,1));
    assert(fp_open_incarnation(&pool,root,6,6,1,&parent,&a));
    assert(fp_open_incarnation(&pool,parent,4,4,1,&child,&b));
    assert(fp_open_incarnation(&pool,child,2,2,1,&grandchild,&c));
    assert(!fp_open_incarnation(&pool,child,3,3,1,&refused,&b) && !refused);
    assert(fp_usage_read(&pool,root,&u) && u.subtree_used==3 && u.delegated==6);
    assert(fp_retire(&pool,a) && fp_scrub_lease(&pool,a) && !fp_close_budget(&pool,parent));
    assert(fp_retire(&pool,b) && fp_scrub_lease(&pool,b) && !fp_close_budget(&pool,child));
    assert(fp_retire(&pool,c) && fp_scrub_lease(&pool,c) && fp_close_budget(&pool,grandchild));
    assert(fp_close_budget(&pool,child) && !fp_drop_incarnation(&pool,child));
    assert(fp_drop_incarnation(&pool,grandchild) && fp_drop_incarnation(&pool,child));
    assert(fp_close_budget(&pool,parent) && fp_drop_incarnation(&pool,parent));
    assert(fp_usage_read(&pool,root,&u) && !u.delegated && !u.subtree_used && u.reserve==6);
    puts("Frame pool host: nested incarnations cannot outlive or overdraw ancestors PASS");
}
static void elastic_incarnations(void) {
    const uint64_t native=10,storage=20,recovery=UINT64_MAX;
    const fp_budget roots[]={{native,5,0,0},{storage,2,2,0}};
    assert(fp_init_spans(&pool,pool.small,FP_FRAMES,FP_FRAMES,incarnation_page,0,1,recovery));
    assert(fp_configure(&pool,roots,2));
    uint64_t parent, child, peer;
    fp_lease a,b,c,data[2],disk[2],rescue;
    assert(fp_open_incarnation(&pool,native,4,0,1,&parent,&a));
    assert(fp_open_incarnation(&pool,parent,3,0,1,&child,&b));
    assert(fp_open_incarnation(&pool,native,5,0,1,&peer,&c));
    fp_usage usage;
    assert(fp_usage_read(&pool,native,&usage) && usage.subtree_used==3 && !usage.delegated);
    assert(fp_take_many(&pool,child,2,data));
    fp_lease untouched={0};
    assert(!fp_take(&pool,child,&untouched) && !fp_take(&pool,peer,&untouched) && !untouched.serial);
    assert(fp_take_many(&pool,storage,2,disk) && fp_take(&pool,recovery,&rescue));
    assert(rescue.index==FP_FRAMES-1 && disk[1].index<rescue.index);
    assert(fp_retire(&pool,data[0]) && fp_scrub_lease(&pool,data[0]) && fp_take(&pool,peer,&untouched));
    assert(untouched.index==data[0].index && untouched.serial>data[0].serial);
    puts("Frame pool host: elastic incarnations charge only live frames, respect ancestry and leave service and recovery guarantees PASS");
}
static void incarnation_ids(void) {
    const uint64_t first=UINT64_C(1)<<62, end=UINT64_C(1)<<63;
    const fp_budget root={10,2,2,0}, reserved={first+7,1,1,0};
    assert(fp_init_spans(&pool,pool.small,FP_FRAMES,FP_FRAMES,incarnation_page,0,1,first));
    assert(!fp_configure(&pool,&reserved,1) && fp_configure(&pool,&root,1));
    uint64_t id=0;
    fp_lease lease;
    assert(fp_open_incarnation(&pool,10,1,1,1,&id,&lease) && id==first+1);
    assert(fp_retire(&pool,lease) && fp_close_budget(&pool,id) &&
           fp_scrub_lease(&pool,lease) && fp_drop_incarnation(&pool,id));
    pool.incarnation_sequence=end-first-1; /* force the end of the ID range */
    assert(fp_open_incarnation(&pool,10,1,1,1,&id,&lease) && id==end-1);
    fp_lease untouched={0};
    uint64_t output=0;
    assert(!fp_open_incarnation(&pool,10,1,1,1,&output,&untouched) && !output && !untouched.serial);
    assert(fp_retire(&pool,lease) && fp_close_budget(&pool,id) &&
           fp_scrub_lease(&pool,lease) && fp_drop_incarnation(&pool,id));
    assert(fp_close_budget(&pool,10) && !fp_renew_root(&pool,10,first+1));
    puts("Frame pool host: child identities skip recovery, stop before wraparound and cannot be reused as roots PASS");
}
static void incarnation_scale(void) {
    enum { recovery_frames=16, nvme_frames=5, service_frames=40, fixed_frames=584,
           runtime_frames=FP_CAPACITY-recovery_frames-nvme_frames-service_frames };
    const uint64_t runtime=10, services=20, nvme=30, recovery=UINT64_MAX;
    const fp_budget roots[]={{runtime,runtime_frames,runtime_frames,0},
                             {services,service_frames,service_frames,0},
                             {nvme,nvme_frames,nvme_frames,0}};
    assert(fp_init_spans(&pool,runs,FP_CAPACITY,FP_CAPACITY,spread,0,recovery_frames,recovery) &&
           fp_configure(&pool,roots,3));
    uint64_t client,service[2];
    fp_lease jobs[2][service_frames/2], io[nvme_frames], undo[recovery_frames];
    assert(fp_open_incarnation(&pool,runtime,runtime_frames,runtime_frames,fixed_frames,&client,whole));
    assert(fp_open_incarnation(&pool,services,service_frames/2,service_frames/2,service_frames/2,&service[0],jobs[0]));
    assert(fp_take_many(&pool,client,runtime_frames-fixed_frames,whole+fixed_frames));
    assert(fp_open_incarnation(&pool,services,service_frames/2,service_frames/2,service_frames/2,&service[1],jobs[1]));
    assert(fp_take_many(&pool,nvme,nvme_frames,io) &&
           fp_take_many(&pool,recovery,recovery_frames,undo));
    for(unsigned j=0;j<runtime_frames;j++) assert(whole[j].index==j+(j>=fixed_frames?service_frames/2:0));
    fp_lease untouched={0};
    uint64_t denied=99;
    assert(!fp_take(&pool,client,&untouched) &&
           !fp_open_incarnation(&pool,services,1,1,1,&denied,&untouched) &&
           !untouched.serial && denied==99);
    for(unsigned j=0;j<runtime_frames;j++) assert(fp_retire(&pool,whole[j]));
    assert(fp_close_budget(&pool,client) && fp_scrub_many(&pool,client,whole,runtime_frames) &&
           fp_drop_incarnation(&pool,client));
    for(unsigned slot=0;slot<2;slot++) {
        for(unsigned j=0;j<service_frames/2;j++) assert(fp_retire(&pool,jobs[slot][j]));
        assert(fp_close_budget(&pool,service[slot]) &&
               fp_scrub_many(&pool,service[slot],jobs[slot],service_frames/2) &&
               fp_drop_incarnation(&pool,service[slot]));
    }
    for(unsigned j=0;j<nvme_frames;j++) assert(fp_retire(&pool,io[j]));
    for(unsigned j=0;j<recovery_frames;j++) assert(fp_retire(&pool,undo[j]));
    assert(fp_scrub_many(&pool,nvme,io,nvme_frames) &&
           fp_scrub_many(&pool,recovery,undo,recovery_frames));
    fp_usage u;
    assert(fp_usage_read(&pool,runtime,&u) && u.reserve==runtime_frames &&
           !u.subtree_used && !u.delegated && pool.budget_count==3 && pool.used==3);
    puts("Frame pool host: worker-sized admission, two peers, NVMe and recovery coexist at capacity PASS");
}
static void codec_sibling_capacity(void) {
    enum { native=FP_CAPACITY+FP_NATIVE_FIXED_FRAMES+FP_NATIVE_LEAF_FRAMES, codec=FP_NATIVE_CODEC_FRAMES,
           service=FP_NATIVE_BROKER_SLOT_FRAMES, nvme=5, reserve=16 };
    _Static_assert(native+codec+2*service+nvme+reserve==FP_INTEGRATED_FRAMES,
                   "integrated test models the exact native reservations");
    const uint64_t recovery=UINT64_MAX;
    const fp_budget budgets[]={{1,native,native,0},{2,codec,codec,0},
                               {3,service,service,0},{4,service,service,0},{5,nvme,nvme,0}};
    static fp_lease native_lease[native];
    fp_lease scratch[codec], a[service], b[service], io[nvme], undo[reserve], extra={0};
    uint64_t worker=0, decoder=0;
    assert(fp_init_spans(&pool,runs,FP_INTEGRATED_FRAMES,FP_INTEGRATED_FRAMES,
                         spread,0,reserve,recovery) && fp_configure(&pool,budgets,5) &&
           fp_take_many(&pool,3,service,a) && fp_take_many(&pool,4,service,b) &&
           fp_take_many(&pool,5,nvme,io) &&
           fp_open_incarnation(&pool,1,native,native,FP_NATIVE_FIXED_FRAMES,&worker,native_lease) &&
           fp_take_many(&pool,worker,FP_CAPACITY+FP_NATIVE_LEAF_FRAMES,native_lease+FP_NATIVE_FIXED_FRAMES));
    assert(!fp_take(&pool,worker,&extra) && !extra.serial);
    for(unsigned round=0;round<2;round++) {
        const uint64_t old=decoder;
        assert(fp_open_incarnation(&pool,2,codec,codec,codec,&decoder,scratch) && decoder>old &&
               !fp_take(&pool,decoder,&extra) && !extra.serial);
        uint8_t *page=fp_map(&pool,scratch[0]);
        assert(page && !page[0]);
        page[0]=0x6a;
        assert(fp_unmapped(&pool,scratch[0]));
        if(!round) assert(fp_take_many(&pool,recovery,reserve,undo));
        for(unsigned j=0;j<codec;j++) assert(fp_retire(&pool,scratch[j]));
        assert(fp_scrub_many(&pool,decoder,scratch,codec) && fp_close_budget(&pool,decoder) &&
               fp_drop_incarnation(&pool,decoder));
        fp_usage u;
        assert(fp_usage_read(&pool,worker,&u) && u.owned==native &&
               fp_usage_read(&pool,2,&u) && u.reserve==codec && !u.subtree_used);
    }
    puts("Frame pool host: codec sibling fits twice beside fully backed native worker, broker, NVMe and recovery PASS");
}

static void broker_slot_capacity(void) {
    enum { max=FP_NATIVE_BROKER_SLOT_FRAMES, spare=16, n=2*max+spare };
    const uint64_t active=3,candidate=4,recovery=UINT64_MAX;
    const fp_budget roots[]={{active,max,max,0},{candidate,max,max,0}};
    fp_lease a[max], b[max], keep[spare];
    assert(fp_init_spans(&pool,runs,n,n,spread,0,spare,recovery) &&
           fp_configure(&pool,roots,2));
    assert(fp_take_many(&pool,active,max,a) &&
           fp_take_many(&pool,candidate,max,b));
    /* The largest supported RX copies and both PTE pages fit without
       taking a recovery frame or using the old slot's charges. */
    assert(a[max-1].index<b[0].index && b[max-1].index==2*max-1);
    assert(fp_take_many(&pool,recovery,spare,keep) && keep[0].index==2*max);
    uint8_t *old=fp_physical(&pool,a[max-1].index);
    old[0]=0x42;
    for(unsigned i=0;i<max;i++) {
        uint8_t *bytes=fp_map(&pool,b[i]);
        assert(bytes);
        bytes[FP_BYTES-1]=0x39;
        assert(fp_unmapped(&pool,b[i]) && fp_retire(&pool,b[i]));
    }
    assert(fp_scrub_many(&pool,candidate,b,max) && fp_close_budget(&pool,candidate));
    assert(fp_renew_root(&pool,candidate,5) && fp_take_many(&pool,5,max,b));
    for(unsigned i=0;i<max;i++)
        assert(!fp_physical(&pool,b[i].index)[FP_BYTES-1]);
    fp_usage u;
    assert(old[0]==0x42 && fp_usage_read(&pool,active,&u) && u.owned==max);
    puts("Frame pool host: two full native broker slots coexist without borrowing recovery; candidate reuse scrubbed PASS");
}
static void summary(void) {
    fp_init(&pool,pool_bytes);
    fp_summary s;
    fp_owner_row rows[2];
    assert(fp_summarize(&pool,&s,rows,2) && s.frames==FP_FRAMES && !s.owners &&
           s.fresh+s.zero==FP_FRAMES);
    fp_lease a[3],b,c,d;
    assert(fp_take_many(&pool,7,3,a) && fp_take(&pool,9,&b) && fp_take(&pool,11,&c) &&
           fp_take(&pool,13,&d));
    assert(fp_dma_pin(&pool,a[0]) && fp_loan_grant(&pool,b,7));
    assert(fp_retire(&pool,c));
    assert(fp_summarize(&pool,&s,rows,2));
    /* Owner 7 holds most; 9 next; 11 (dirty) and 13 are beyond two rows. */
    assert(s.owned==5 && s.dirty==1 && s.dma==1 && s.loaned==1 && s.owners==4 && s.more==2);
    assert(rows[0].owner==7 && rows[0].owned==3 && rows[0].dma==1);
    assert(rows[1].owner==9 && rows[1].owned==1 && rows[1].loaned==1);
    fp_owner_row all[8];
    assert(fp_summarize(&pool,&s,all,8) && s.owners==4 && !s.more);
    assert(all[3].owned+all[2].owned==1 && all[2].dirty+all[3].dirty==1);
    /* The largest holder enters late and has two nonadjacent runs. */
    fp_init(&pool,pool_bytes);
    fp_lease extra[2], interleaved;
    assert(fp_take(&pool,7,&b) && fp_take(&pool,9,&c) && fp_take(&pool,13,&d) &&
           fp_take(&pool,9,&interleaved) && fp_take_many(&pool,13,2,extra));
    assert(fp_summarize(&pool,&s,rows,2) && s.owners==3 && s.more==1);
    assert(rows[0].owner==13 && rows[0].owned==3);
    assert(rows[1].owner==9 && rows[1].owned==2);
    assert(fp_summarize(&pool,&s,0,0) && s.owners==3 && s.more==3);
    assert(!fp_summarize(0,&s,rows,2));
    /* An inconsistent table is refused, not walked. */
    const unsigned saved=pool.runs[0].count;
    pool.runs[0].count=saved+1;
    assert(!fp_summarize(&pool,&s,all,8));
    pool.runs[0].count=saved;
    pool.used=0;
    assert(!fp_summarize(&pool,&s,all,8));
    puts("Frame pool host: ownership summary by owner and state, bounded, refuses an inconsistent table PASS");
}
int main(void) {
    summary();
    fp_init(&pool,pool_bytes);
    for(uint64_t round=1;round<=4096;round++) {
        fp_lease a, b;
        assert(fp_take(&pool,round*2-1,&a));
        uint8_t *frame=fp_map(&pool,a);
        assert(frame && !fp_map(&pool,a) && !fp_retire(&pool,a));
        for(unsigned i=0;i<FP_BYTES;i++) {
            assert(frame[i]==0);
            frame[i]=0x43;
        }
        uint64_t grant=fp_dma_pin(&pool,a);
        assert(grant && !fp_dma_pin(&pool,a));
        assert(fp_unmapped(&pool,a) && !fp_unmapped(&pool,a));
        assert(fp_retire(&pool,a) && !fp_map(&pool,a) && !fp_retire(&pool,a));
        assert(fp_scrub(&pool,FP_FRAMES)==0 && frame[0]==0x43 && frame[FP_BYTES-1]==0x43);
        assert(!fp_dma_done(&pool,a,grant+1) && fp_dma_done(&pool,a,grant));
        assert(!fp_dma_done(&pool,a,grant) && fp_scrub(&pool,0)==0);
        assert(fp_scrub(&pool,1)==1 && fp_take(&pool,round*2,&b));
        assert(a.index==b.index && a.serial!=b.serial && !fp_map(&pool,a));
        uint8_t *reclaimed=fp_map(&pool,b);
        assert(reclaimed==frame);
        for(unsigned i=0;i<FP_BYTES;i++) assert(reclaimed[i]==0);
        uint64_t new_grant=fp_dma_pin(&pool,b);
        assert(new_grant && new_grant!=grant && !fp_dma_done(&pool,b,grant));
        assert(fp_dma_done(&pool,b,new_grant));
        assert(fp_unmapped(&pool,b) && fp_retire(&pool,b) && fp_scrub(&pool,1)==1);
    }
    fp_lease untouched={0,0,0};
    pool.sequence=UINT64_MAX;
    assert(!fp_take(&pool,1,&untouched) && !untouched.serial);
    printf("Frame pool host: 4096 reuse cycles; mapping, grant, scrub and serial invariants PASS\n");
    check_budgets();
    check_delegation();
    check_loans();
    exact_reclaim();
    batch_reclaim();
    renewal();
    renewal_backing();
    incarnation_admission();
    incarnation_scale();
    codec_sibling_capacity();
    broker_slot_capacity();
    nested_incarnations();
    incarnation_ids();
    elastic_incarnations();
    scale();
    return 0;
}
