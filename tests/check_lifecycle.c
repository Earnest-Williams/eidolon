/* F3 conformance: drive the existing mechanisms through every transition
 * the lifecycle vocabulary names, with a remount ("restart") in each
 * state, and check that the normative mappings in src/lifecycle.h and
 * guest/native_fs_receipt.h report them. */
#define _POSIX_C_SOURCE 200809L
#include "efs.h"
#include "efs_service_internal.h"
#include "lifecycle.h"
#include "../guest/native_fs_receipt.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>

enum { N=400 };
static uint8_t persist[N][EFS_BLOCK], volatile_disk[N][EFS_BLOCK];
static efs f;
static unsigned operation, fail_at, durable_failure;

static void put(uint8_t *d,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) d[i]=(uint8_t)(x>>(8*i));
}
static void seal(uint8_t *d) { put(d+4092,4,efs_crc(d,4092)); }
static int rd(void *ctx,uint64_t n,void *p) {
    (void)ctx; assert(n<N); memcpy(p,volatile_disk[n],EFS_BLOCK); return 1;
}
static int wr(void *ctx,uint64_t n,const void *p) {
    (void)ctx; assert(n<N);
    if(++operation==fail_at) return 0;
    memcpy(volatile_disk[n],p,EFS_BLOCK);
    return 1;
}
/* A failing flush either loses the cache or, with durable_failure, makes
   it durable and still reports failure: the outcome the caller cannot know. */
static int flush(void *ctx) {
    (void)ctx;
    if(++operation==fail_at) {
        if(durable_failure) memcpy(persist,volatile_disk,sizeof(persist));
        return 0;
    }
    memcpy(persist,volatile_disk,sizeof(persist));
    return 1;
}
static efs_device dev={0,N,rd,wr,flush};
static int entropy(void *ctx,uint8_t id[16]) {
    (void)ctx;
    for(size_t n=0;n<16;) {
        ssize_t got=getrandom(id+n,16-n,0);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return 0;
        n+=(size_t)got;
    }
    return 1;
}
/* A restart: everything volatile is lost; only flushed blocks survive. */
static void restart(void) {
    memcpy(volatile_disk,persist,sizeof(persist));
    operation=fail_at=durable_failure=0;
    assert(efs_mount(&f,dev)==EFS_OK);
    efs_set_entropy(&f,entropy,0);
    efs_set_rollback_fence(&f,nf_receipt_fence,&f);
}
static void format_volume(int namespace) {
    memset(persist,0,sizeof(persist));
    memcpy(persist[0],"EIDFS002",8);
    put(persist[0]+8,4,2); persist[0][64]=0x46; put(persist[0]+12,4,EFS_BLOCK); put(persist[0]+16,8,N);
    put(persist[0]+24,8,1); put(persist[0]+32,8,1); seal(persist[0]);
    memcpy(persist[1],"EFSROOT2",8); put(persist[1]+8,8,1); seal(persist[1]);
    restart();
    assert(!efs_begin(&f,"/") && (!namespace || !efs_namespace_enable(&f)) && !efs_create(&f,"/work",EFS_DIR) &&
           !efs_create(&f,"/work/a",EFS_FILE) && !efs_write(&f,"/work/a",0,"alpha",5) &&
           !efs_commit(&f,0,0));
}
static void format_random_ids(void) { format_volume(1); }
static enum lc_binding binding(const char *path) {
    efs_info info;
    enum lc_binding state;
    assert(lc_binding_from_efs(efs_stat(&f,0,0,path,&info),&state));
    return state;
}

static void bindings(void) {
    format_random_ids();
    assert(binding("/work/a")==LC_BOUND && binding("/work/b")==LC_DANGLING);
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/work/a","/work/b") && !efs_commit(&f,0,0));
    assert(binding("/work/a")==LC_DANGLING && binding("/work/b")==LC_BOUND);
    restart();
    assert(binding("/work/a")==LC_DANGLING && binding("/work/b")==LC_BOUND);
    efs_info info;
    enum lc_binding state;
    assert(!lc_binding_from_efs(efs_stat(&f,0,0,"bad",&info),&state)); /* not a binding answer */
    puts("Lifecycle bindings: bound and dangling across rename and restart PASS");
}

static void capabilities(void) {
    format_random_ids();
    uint8_t byte;
    size_t got;
    /* A reader lease: valid, then stale after a restart (ended mount). */
    uint64_t lease;
    efs_info info;
    assert(!efs_lease_open(&f,"/work/a",&lease,&info));
    assert(lc_capability_from_efs(efs_lease_read(&f,lease,0,&byte,1,&got))==LC_VALID);
    restart();
    assert(lc_capability_from_efs(efs_lease_read(&f,lease,0,&byte,1,&got))==LC_STALE);
    /* A file target (capability): survives rename, stale once unbound. */
    efs_target target;
    assert(!efs_target_file(&f,"/work/a",&target));
    assert(lc_capability_from_efs(efs_target_stat(&f,&target,&info))==LC_VALID);
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/work/a","/work/moved") && !efs_commit(&f,0,0));
    restart();
    assert(lc_capability_from_efs(efs_target_stat(&f,&target,&info))==LC_VALID);
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/work/moved") && !efs_commit(&f,0,0));
    assert(lc_capability_from_efs(efs_target_stat(&f,&target,&info))==LC_STALE);
    restart();
    assert(lc_capability_from_efs(efs_target_stat(&f,&target,&info))==LC_STALE);
    /* A retained version: valid while the generation is retained. */
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/work/c",EFS_FILE) && !efs_commit(&f,0,0));
    const uint64_t gen=efs_generation(&f);
    assert(lc_capability_from_efs(efs_read_version(&f,gen,"/work/c",0,&byte,0,&got))==LC_VALID);
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/c",0,"y",1) && !efs_commit(&f,0,0));
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/c",0,"x",1) && !efs_commit(&f,0,0));
    assert(lc_capability_from_efs(efs_read_version(&f,gen,"/work/c",0,&byte,1,&got))==LC_STALE);
    /* Service handles: an epoch ends when the service is rebound (broker
       replacement); handles from the old epoch are stale, not reissued. */
    static efs_service svc;
    es_bind(&svc,&f);
    es_transaction tx={0};
    es_version none={0};
    es_object object;
    es_info einfo;
    assert(!es_grant(&svc,7,"/work",0) && !es_begin(&svc,7,&tx) &&
           !es_open(&svc,7,tx,none,"/work/c",&object));
    assert(lc_capability_from_efs((efs_rc)es_stat(&svc,7,object,&einfo))==LC_VALID);
    es_bind(&svc,&f);
    assert(lc_capability_from_efs((efs_rc)es_stat(&svc,7,object,&einfo))==LC_STALE);
    /* A session cut off by its transport: same answer. */
    assert(!es_grant(&svc,8,"/work",0) && !es_begin(&svc,8,&tx) &&
           !es_open(&svc,8,tx,none,"/work/c",&object));
    es_disconnect(&svc,8);
    assert(lc_capability_from_efs((efs_rc)es_stat(&svc,8,object,&einfo))==LC_STALE);
    assert(lc_capability_from_efs(EFS_DENIED)==LC_REVOKED);
    puts("Lifecycle capabilities: leases, file targets, versions and service epochs go stale, never silently retarget PASS");
}

static void volume_service(void) {
    format_random_ids();
    assert(lc_volume(&f)==LC_AVAILABLE);
    /* A commit failing after its first write leaves the mount unavailable
       until a restart; nothing is answered from it meanwhile. */
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/a",0,"beta",4));
    fail_at=operation+1;
    assert(efs_commit(&f,0,0)==EFS_IO && lc_volume(&f)==LC_UNAVAILABLE);
    restart();
    assert(lc_volume(&f)==LC_AVAILABLE);
    /* Damage the newer bank's superblock: the namespace volume mounts
       quarantined (restarting) until the survivor is accepted. */
    const uint64_t gen=efs_generation(&f);
    uint8_t *super=persist[gen%2?0:N-1];
    super[100]^=1;
    restart();
    assert(lc_volume(&f)==LC_RESTARTING && efs_generation(&f)==gen-1);
    restart(); /* still restarting: a restart does not lift it */
    assert(lc_volume(&f)==LC_RESTARTING);
    assert(!efs_namespace_accept_surviving(&f,0,0) && lc_volume(&f)==LC_AVAILABLE);
    restart();
    assert(lc_volume(&f)==LC_AVAILABLE);
    efs unmounted={0};
    assert(lc_volume(&unmounted)==LC_UNAVAILABLE);
    puts("Lifecycle service: available, unavailable after a failed commit, restarting under quarantine PASS");
}

/* Unknown is resolved by receipt: cut a receipted commit at every write
   and flush, restart, and check that the receipt alone decides. */
static void operations(void) {
    unsigned cuts=0, committed=0, failed=0;
    uint8_t digest[32];
    memset(digest,0x5a,sizeof(digest));
    for(unsigned mode=0;mode<2;mode++) for(unsigned cut=1;;cut++) {
        format_random_ids();
        durable_failure=mode;
        const uint64_t before=efs_generation(&f);
        uint64_t gen,highest,time;
        assert(nf_receipt_state(nf_receipt(&f,42,digest,&gen,&highest,&time))==LC_FAILED);
        assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/a",0,"gamma",5) &&
               nf_receipt_stage(&f,42,digest,UINT64_C(1700000000000000000))==NF_RECEIPT_OK);
        fail_at=operation+cut;
        const efs_rc rc=efs_commit(&f,0,0);
        const enum lc_operation seen=lc_commit(rc,&f.diag);
        if(rc==EFS_OK) {
            assert(seen==LC_COMMITTED && fail_at>operation);
            break;
        }
        assert(seen==LC_UNKNOWN);
        ++cuts;
        restart();
        const enum lc_operation resolved=nf_receipt_state(nf_receipt(&f,42,digest,&gen,&highest,&time));
        assert(resolved==LC_COMMITTED || resolved==LC_FAILED);
        assert((resolved==LC_COMMITTED)==(efs_generation(&f)==before+1));
        if(resolved==LC_COMMITTED) {
            ++committed;
            assert(gen==before+1 && time==UINT64_C(1700000000000000000));
        } else ++failed;
        /* A different request under the same ID is never mistaken for it. */
        uint8_t other[32];
        memset(other,0x33,sizeof(other));
        if(resolved==LC_COMMITTED)
            assert(nf_receipt_state(nf_receipt(&f,42,other,&gen,&highest,&time))==LC_FAILED);
    }
    /* A commit refused before any write fails without uncertainty. */
    format_random_ids();
    assert(!efs_begin(&f,"/work") && efs_commit(&f,0,0)==EFS_OK); /* untouched: no-op */
    assert(lc_commit(EFS_LIMIT,&f.diag)==LC_FAILED);
    assert(nf_receipt_state(NF_RECEIPT_RETIRED)==LC_UNKNOWN && nf_receipt_state(NF_RECEIPT_STORAGE)==LC_UNKNOWN);
    assert(!strcmp(lc_operation_name(LC_UNKNOWN),"unknown") && !strcmp(lc_service_name(LC_RESTARTING),"restarting") &&
           !strcmp(lc_capability_name(LC_STALE),"stale") && !strcmp(lc_binding_name(LC_DANGLING),"dangling"));
    printf("Lifecycle operations: %u cut commits unknown, each resolved by receipt (%u committed, %u failed) PASS\n",
           cuts,committed,failed);
    assert(cuts && committed && failed);
}

/* A rolled-back view cannot prove absence: commit with a receipt, damage
   the newest tree so mount falls back, and the missing receipt must read
   as unknown (not failed, which would invite a duplicate retry). It stays
   unknown after the damaged bank is overwritten and across reboots, and
   no ID the lost publication may have spent can be staged again. */
static void lose_newest(uint64_t id,const uint8_t digest[32]) {
    uint64_t gen,highest,time;
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/a",0,"delta",5) &&
           nf_receipt_stage(&f,id,digest,0)==NF_RECEIPT_OK && !efs_commit(&f,0,0));
    const uint64_t committed=efs_generation(&f);
    assert(nf_receipt_state(nf_receipt(&f,id,digest,&gen,&highest,&time))==LC_COMMITTED &&
           gen==committed);
    persist[1+f.active*EFS_BANK][200]^=1; /* the newest root fails its checksum */
    restart();
    assert(efs_generation(&f)==committed-1 && efs_view_may_be_rolled_back(&f));
}
static enum lc_operation state_of(uint64_t id,const uint8_t digest[32],uint64_t *highest) {
    uint64_t gen,time;
    return nf_receipt_state(nf_receipt(&f,id,digest,&gen,highest,&time));
}
static void rolled_back(void) {
    uint8_t digest[32],other[32];
    memset(digest,0x5a,sizeof(digest));
    memset(other,0x33,sizeof(other));
    uint64_t highest;
    for(unsigned path=0;path<3;path++) {
        format_volume(path==2);
        /* An older surviving receipt bounds the window the lost one is in. */
        assert(!efs_begin(&f,"/") && nf_receipt_stage(&f,7,digest,0)==NF_RECEIPT_OK &&
               !efs_write(&f,"/work/a",0,"x",1) && !efs_commit(&f,0,0));
        const uint64_t lost=7+NF_RECEIPT_WINDOW, edge=7+NF_RECEIPT_WINDOW;
        lose_newest(lost,digest);
        assert(nf_receipt(&f,lost,digest,&(uint64_t){0},&highest,0)==NF_RECEIPT_RETIRED);
        assert(state_of(lost,digest,&highest)==LC_UNKNOWN && highest==edge);
        assert(state_of(lost,other,&highest)==LC_UNKNOWN);
        assert(state_of(8,digest,&highest)==LC_UNKNOWN);       /* anywhere in the window */
        assert(state_of(7,digest,&highest)==LC_COMMITTED);      /* the survivor is evidence */
        assert(state_of(7,other,&highest)==LC_FAILED);
        assert(state_of(edge+1,digest,&highest)==LC_FAILED);    /* above the window: never spent */
        restart(); /* a restart does not make absence evidence */
        assert(efs_view_may_be_rolled_back(&f) && state_of(lost,digest,&highest)==LC_UNKNOWN);
        /* No ID in the window may be reused, even by the same request. */
        assert(!efs_begin(&f,"/") && nf_receipt_stage(&f,lost,digest,0)==NF_RECEIPT_RETIRED &&
               nf_receipt_stage(&f,8,digest,0)==NF_RECEIPT_RETIRED);
        efs_discard(&f);
        /* Overwrite the damaged bank: through a receipted commit above the
           window, or through any other publication, here one scoped away
           from /system, or the namespace quarantine's accept-surviving,
           where the fence joins the draft on its own. */
        assert(efs_namespace_quarantined(&f)==(path==2));
        if(path==0) {
            assert(!efs_begin(&f,"/") && !efs_create(&f,"/work/b",EFS_FILE) && !efs_write(&f,"/work/b",0,"e",1) &&
                   nf_receipt_stage(&f,edge+NF_RECEIPT_WINDOW+1,digest,0)==NF_RECEIPT_LIMIT &&
                   nf_receipt_stage(&f,edge+1,digest,0)==NF_RECEIPT_OK && !efs_commit(&f,0,0));
            assert(state_of(edge+1,digest,&highest)==LC_COMMITTED);
        } else if(path==2) assert(!efs_namespace_accept_surviving(&f,0,0));
        else assert(!efs_begin(&f,"/work") && !efs_create(&f,"/work/b",EFS_FILE) && !efs_write(&f,"/work/b",0,"e",1) && !efs_commit(&f,0,0));
        assert(!efs_view_may_be_rolled_back(&f));
        for(unsigned boot=0;boot<2;boot++) {
            assert(state_of(lost,digest,&highest)==LC_UNKNOWN && state_of(8,other,&highest)==LC_UNKNOWN);
            assert(state_of(7,digest,&highest)==LC_COMMITTED && highest>=edge);
            assert(!efs_begin(&f,"/") && nf_receipt_stage(&f,lost,digest,0)==NF_RECEIPT_RETIRED);
            efs_discard(&f);
            restart();
            assert(!efs_view_may_be_rolled_back(&f));
        }
        /* The next fresh ID, as automatic numbering would choose, works. */
        assert(state_of(highest+1,digest,&highest)==LC_FAILED);
        const uint64_t next=highest+1;
        assert(!efs_begin(&f,"/") && nf_receipt_stage(&f,next,digest,0)==NF_RECEIPT_OK &&
               !efs_commit(&f,0,0) && state_of(next,digest,&highest)==LC_COMMITTED);
    }
    /* With no surviving ledger the lost receipt was the first: window 1..W. */
    format_volume(0);
    lose_newest(42,digest);
    assert(state_of(42,digest,&highest)==LC_UNKNOWN && highest==NF_RECEIPT_WINDOW);
    assert(!efs_begin(&f,"/work") && !efs_create(&f,"/work/b",EFS_FILE) && !efs_write(&f,"/work/b",0,"e",1) && !efs_commit(&f,0,0));
    restart();
    assert(state_of(42,digest,&highest)==LC_UNKNOWN && highest==NF_RECEIPT_WINDOW);
    puts("Lifecycle receipts: receipts lost to rollback stay unknown after republish and reboot, and their IDs are fenced PASS");
}

int main(void) {
    bindings();
    capabilities();
    volume_service();
    operations();
    rolled_back();
    return 0;
}
