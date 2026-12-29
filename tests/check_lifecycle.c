/* F3 conformance: exercise the lifecycle transitions implemented by the
 * storage stack, including remount and service replacement. Device
 * permanence and other not-yet-reported states are outside this fixture. */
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
}
static void format_volume(int namespace) {
    memset(persist,0,sizeof(persist));
    memcpy(persist[0],"EIDFS003",8);
    put(persist[0]+8,4,3); persist[0][64]=0x46; put(persist[0]+12,4,EFS_BLOCK); put(persist[0]+16,8,N);
    put(persist[0]+24,8,1); put(persist[0]+32,8,1); seal(persist[0]);
    memcpy(persist[1],"EFSROOT3",8); put(persist[1]+8,8,1); put(persist[1]+32,8,2); seal(persist[1]);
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
    static efs unmounted;
    assert(lc_volume(&unmounted)==LC_UNAVAILABLE);
    puts("Lifecycle service: available, unavailable after a failed commit, restarting under quarantine PASS");
}

static const uint8_t l0[16]={0};
static enum lc_operation state_of(const uint8_t lineage[16],uint64_t id,
                                  const uint8_t digest[32],uint64_t *highest) {
    uint64_t gen,time;
    unsigned rc=nf_receipt(&f,lineage,id,digest,&gen,highest,&time);
    return nf_receipt_state(rc,efs_lineage_current(&f,lineage));
}
static void stage_receipted(const uint8_t lineage[16],uint64_t id,const uint8_t digest[32]) {
    assert(!efs_begin(&f,"/work") && !efs_write(&f,"/work/a",0,"gamma",5));
    assert(nf_receipt_stage(&f,lineage,id,digest,UINT64_C(1700000000000000000))==NF_RECEIPT_OK);
}
/* Clean interrupted publication preserves L0, so absence there is failure. */
static void operations(void) {
    unsigned cuts=0, committed=0, failed=0;
    uint8_t digest[32],other[32]={0};
    memset(digest,0x5a,sizeof(digest));
    for(unsigned mode=0;mode<2;mode++) for(unsigned cut=1;;cut++) {
        format_random_ids();
        durable_failure=mode;
        const uint64_t before=efs_generation(&f);
        uint64_t highest;
        assert(state_of(l0,42,digest,&highest)==LC_FAILED);
        stage_receipted(l0,42,digest);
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
        assert(!efs_lineage_changed(&f));
        const enum lc_operation resolved=state_of(l0,42,digest,&highest);
        assert(resolved==LC_COMMITTED || resolved==LC_FAILED);
        assert((resolved==LC_COMMITTED)==(efs_generation(&f)==before+1));
        if(resolved==LC_COMMITTED) {
            uint64_t gen,time;
            ++committed;
            assert(nf_receipt(&f,l0,42,digest,&gen,&highest,&time)==NF_RECEIPT_OK &&
                   gen==before+1 && time==UINT64_C(1700000000000000000));
            assert(state_of(l0,42,other,&highest)==LC_FAILED);
        } else ++failed;
    }
    format_random_ids();
    assert(!efs_begin(&f,"/work") && efs_commit(&f,0,0)==EFS_OK);
    assert(lc_commit(EFS_LIMIT,&f.diag)==LC_FAILED);
    for(int current=0;current<2;current++) {
        assert(lc_receipt(LC_RECEIPT_PRESENT,current)==LC_COMMITTED);
        assert(lc_receipt(LC_RECEIPT_CONFLICT,current)==LC_FAILED);
        assert(lc_receipt(LC_RECEIPT_ABSENT,current)==(current?LC_FAILED:LC_UNKNOWN));
        assert(lc_receipt(LC_RECEIPT_RETIRED,current)==LC_UNKNOWN);
        assert(lc_receipt(LC_RECEIPT_UNREADABLE,current)==LC_UNKNOWN);
    }
    assert(!strcmp(lc_operation_name(LC_UNKNOWN),"unknown") && !strcmp(lc_service_name(LC_RESTARTING),"restarting") &&
           !strcmp(lc_capability_name(LC_STALE),"stale") && !strcmp(lc_binding_name(LC_DANGLING),"dangling"));
    printf("Lifecycle operations: %u cut commits unknown, checked by receipt (%u committed, %u failed) PASS\n",
           cuts,committed,failed);
    assert(cuts && committed && failed);
}
static void lose_newest(uint64_t id,const uint8_t digest[32]) {
    stage_receipted(l0,id,digest);
    assert(!efs_commit(&f,0,0));
    const uint64_t committed=efs_generation(&f);
    uint64_t highest;
    assert(state_of(l0,id,digest,&highest)==LC_COMMITTED);
    persist[1+f.active][200]^=1;
    restart();
    assert(efs_generation(&f)==committed-1 && efs_view_may_be_rolled_back(&f));
}
static void rolled_back(void) {
    uint8_t digest[32], l1[16], other[32]={0};
    memset(digest,0x5a,sizeof(digest));
    uint64_t highest;
    for(unsigned path=0;path<3;path++) {
        format_volume(path==2);
        lose_newest(5,digest);
        assert(state_of(l0,5,digest,&highest)==LC_UNKNOWN);
        restart();
        assert(efs_view_may_be_rolled_back(&f) && state_of(l0,5,digest,&highest)==LC_UNKNOWN);
        assert(efs_namespace_quarantined(&f)==(path==2));
        assert(!efs_lineage(&f,l1,0) && memcmp(l1,l0,16));
        assert(nf_receipt_stage(&f,l0,5,digest,0)==NF_RECEIPT_STALE);
        if(path==2) assert(!efs_namespace_accept_surviving(&f,0,0));
        if(path==1) {
            assert(!efs_begin(&f,"/work") && !efs_write(&f,"/work/a",0,"unrelated",9));
            assert(!efs_commit(&f,0,0));
        }
        stage_receipted(l1,5,digest);
        assert(!efs_commit(&f,0,0));
        for(unsigned boot=0;boot<3;boot++) {
            assert(!efs_view_may_be_rolled_back(&f));
            assert(state_of(l0,5,digest,&highest)==LC_UNKNOWN && highest==5);
            assert(state_of(l1,5,digest,&highest)==LC_COMMITTED);
            if(boot<2) restart();
        }
    }

    format_volume(0);
    stage_receipted(l0,9,digest);
    assert(!efs_commit(&f,0,0));
    lose_newest(10,digest);
    assert(!efs_lineage(&f,l1,0));
    assert(state_of(l0,9,digest,&highest)==LC_COMMITTED);
    assert(state_of(l0,9,other,&highest)==LC_FAILED);
    assert(state_of(l1,5,digest,&highest)==LC_UNKNOWN && highest==9);
    assert(nf_receipt_stage(&f,l1,5,digest,0)==NF_RECEIPT_LIMIT);
    stage_receipted(l1,10,digest);
    assert(!efs_commit(&f,0,0));
    restart();
    assert(state_of(l0,10,digest,&highest)==LC_UNKNOWN);
    assert(state_of(l1,10,digest,&highest)==LC_COMMITTED);
    puts("Lifecycle receipts: identical ID and bytes cannot resolve a lost older-lineage receipt PASS");
}
static void legacy_ledgers(void) {
    uint8_t digest[32]={0}, raw[8+56]={0};
    uint64_t gen, highest, time;
    for(unsigned version=1;version<=2;version++) {
        format_volume(0);
        memcpy(raw,"EIDNFS1",8); raw[6]=(uint8_t)('0'+version);
        put(raw+8,8,5); put(raw+16,8,2); put(raw+56,8,1234);
        assert(!efs_begin(&f,"/") && !efs_create(&f,"/system",EFS_DIR) &&
               !efs_create(&f,"/system/native-fs-receipts",EFS_FILE) &&
               !efs_replace(&f,"/system/native-fs-receipts",raw,8+(version==1?48:56)) &&
               !efs_commit(&f,0,0));
        assert(nf_receipt(&f,l0,5,digest,&gen,&highest,&time)==NF_RECEIPT_OK);
        assert(gen==2 && highest==5 && time==(version==1?0u:1234u));
        stage_receipted(l0,6,digest);
        assert(!efs_commit(&f,0,0));
        restart();
        assert(nf_receipt(&f,l0,5,digest,&gen,&highest,&time)==NF_RECEIPT_OK);
        assert(gen==2 && highest==6 && time==(version==1?0u:1234u));
        assert(state_of((uint8_t[16]){1},5,digest,&highest)==LC_UNKNOWN);
    }
    puts("Lifecycle ledgers: v1 and v2 decode as L0 and retain values on upgrade to v3 PASS");
}
static void stale_draft(void) {
    uint8_t digest[32]={0}, l1[16];
    efs_service s={0};
    es_transaction tx;
    es_object file;
    format_volume(0);
    stage_receipted(l0,5,digest);
    assert(!efs_commit(&f,0,0));
    es_bind(&s,&f);
    assert(!es_grant(&s,1,"/work",0) && !es_begin(&s,1,&tx));
    assert(!es_open(&s,1,tx,(es_version){0},"/work/a",&file));
    assert(!es_replace(&s,1,file,"stale",5));
    persist[1+f.active][200]^=1;
    restart();
    efs_set_entropy(&f,0,0);
    assert(es_seal(&s,1,tx)==ES_STALE);
    assert(es_replace(&s,1,file,"stale",5)==ES_STALE);
    assert(es_publish(&s,1,tx,0,0)==ES_STALE);
    es_disconnect(&s,1);
    assert(!es_grant(&s,2,"/work",0) && es_begin(&s,2,&tx)==ES_UNSUPPORTED);
    efs_set_entropy(&f,entropy,0);
    assert(!efs_lineage(&f,l1,0) && !es_begin(&s,2,&tx));
    assert(!es_open(&s,2,tx,(es_version){0},"/work/a",&file));
    assert(!es_replace(&s,2,file,"fresh",5) && !es_seal(&s,2,tx) &&
           !es_publish(&s,2,tx,0,0));
    restart();
    assert(efs_lineage_current(&f,l1));
    puts("Lifecycle drafts: stale transaction cannot seal or publish; a fresh one can PASS");
}

static void stale_version(void) {
    efs_service s={0};
    es_version old,fresh;
    es_object original,reopened;
    size_t n=0;
    char data[3];
    format_volume(0);
    assert(!efs_begin(&f,"/") && !efs_replace(&f,"/work/a","old",3) && !efs_commit(&f,0,0));
    const uint64_t gen=efs_generation(&f);
    es_bind(&s,&f);
    assert(!es_grant(&s,1,"/work",0) && !es_version_open(&s,1,gen,&old));
    assert(!es_open(&s,1,(es_transaction){0},old,"/work/a",&original));
    assert(!es_read(&s,1,original,0,data,sizeof(data),&n) && n==3 && !memcmp(data,"old",3));
    persist[1+f.active][200]^=1;
    restart();
    assert(es_read(&s,1,original,0,data,sizeof(data),&n)==ES_STALE);
    assert(!efs_begin(&f,"/") && !efs_replace(&f,"/work/a","new",3) && !efs_commit(&f,0,0));
    assert(efs_generation(&f)==gen);
    assert(es_read(&s,1,original,0,data,sizeof(data),&n)==ES_STALE);
    assert(es_open(&s,1,(es_transaction){0},old,"/work/a",&reopened)==ES_STALE);
    assert(es_version_close(&s,1,old)==ES_STALE);
    assert(!es_version_open(&s,1,gen,&fresh));
    assert(!es_open(&s,1,(es_transaction){0},fresh,"/work/a",&reopened));
    assert(!es_read(&s,1,reopened,0,data,sizeof(data),&n) && n==3 && !memcmp(data,"new",3));
    puts("Lifecycle versions: remount stales old version handles even when generation is reused PASS");
}

static void stale_writer(void) {
    efs_service s={0};
    es_transaction old,current;
    es_object object;
    format_volume(0);
    es_bind(&s,&f);
    assert(!es_grant(&s,1,"/work",0) && !es_grant(&s,2,"/work",0));
    assert(!es_begin(&s,1,&old) && f.editing);
    assert(!es_open(&s,1,old,(es_version){0},"/work/a",&object));
    assert(es_begin(&s,2,&current)==ES_STATE); /* don't reap a live writer */
    restart();
    assert(!f.editing && es_seal(&s,1,old)==ES_STALE);
    /* An independent resident draft is not owned by the expired writer. */
    assert(!efs_begin(&f,"/work"));
    assert(es_begin(&s,2,&current)==ES_STATE && f.editing);
    efs_discard(&f);
    assert(!es_begin(&s,2,&current));
    assert(es_abort(&s,1,old)==ES_STALE && f.editing);
    assert(es_replace(&s,1,object,"bad",3)==ES_STALE);
    assert(!es_open(&s,2,current,(es_version){0},"/work/a",&object));
    assert(!es_replace(&s,2,object,"fresh",5));
    assert(!es_seal(&s,2,current) && !es_publish(&s,2,current,0,0));
    puts("Lifecycle writers: remount releases stale reservation without touching a fresh draft PASS");
}
/* Replacement must end a service-owned draft but cannot abort the current
   mount's independent resident work, even if an old writer token survives. */
static void rebind_writer(void) {
    efs_service s={0};
    es_transaction tx,fresh;
    es_object old;
    char data[8];
    size_t n;
    for(unsigned mode=0;mode<3;mode++) {
        format_volume(0);
        es_bind(&s,&f);
        assert(!es_grant(&s,7,"/work",0) && !es_begin(&s,7,&tx));
        assert(!es_open(&s,7,tx,(es_version){0},"/work/a",&old));
        assert(!es_replace(&s,7,old,"lost",4));
        if(mode==1) assert(!es_abort(&s,7,tx));
        if(mode==2) restart();
        if(mode) {
            assert(!efs_begin(&f,"/work"));
            assert(!efs_replace(&f,"/work/a","kept",4));
        } else {
            assert(!es_seal(&s,7,tx));
        }
        const unsigned before=operation;
        es_bind(&s,&f);
        assert(operation==before && !s.writer && !s.stream);
        assert(es_begin(&s,7,&fresh)==ES_DENIED);
        assert(es_read(&s,7,old,0,data,sizeof(data),&n)==ES_STALE);
        assert(es_publish(&s,7,tx,0,0)==ES_STALE);
        if(mode) {
            assert(f.editing);
            assert(!efs_read(&f,1,"/work/a",0,data,sizeof(data),&n) &&
                   n==4 && !memcmp(data,"kept",4));
            assert(!efs_commit(&f,0,0));
        } else {
            assert(!f.editing);
        }
        restart();
        assert(!efs_read(&f,0,"/work/a",0,data,sizeof(data),&n));
        if(mode) assert(n==4 && !memcmp(data,"kept",4));
        else assert(n==5 && !memcmp(data,"alpha",5));
        assert(!es_grant(&s,7,"/work",0) && !es_begin(&s,7,&fresh));
        assert(fresh.value!=tx.value && es_abort(&s,7,tx)==ES_STALE && f.editing);
        assert(!es_abort(&s,7,fresh));
    }
    puts("Lifecycle service replacement: retires its own draft and preserves independent drafts PASS");
}

static void receipt_restart_states(void) {
    const uint8_t digest[32]={0x77};
    uint64_t gen,highest,receipt_gen;
    char data[8];
    size_t n;
    format_volume(0);
    const uint64_t before=efs_generation(&f);

    /* A staged draft and its staged receipt are not published evidence. */
    stage_receipted(l0,1,digest);
    assert(f.editing && state_of(l0,1,digest,&highest)==LC_FAILED && highest==0);
    assert(!efs_read(&f,1,"/work/a",0,data,sizeof(data),&n) &&
           n==5 && !memcmp(data,"gamma",5));
    restart();
    assert(!f.editing && efs_generation(&f)==before);
    assert(!efs_read(&f,0,"/work/a",0,data,sizeof(data),&n) &&
           n==5 && !memcmp(data,"alpha",5));
    assert(state_of(l0,1,digest,&highest)==LC_FAILED && highest==0);

    /* A real ledger rotation, not just a mapping of the RETIRED enum. */
    for(uint64_t id=1;id<=65;id++) {
        stage_receipted(l0,id,digest);
        assert(!efs_commit(&f,0,0));
    }
    gen=efs_generation(&f);
    assert(gen==before+65);
    for(unsigned boot=0;boot<2;boot++) {
        restart();
        assert(efs_generation(&f)==gen);
        assert(state_of(l0,1,digest,&highest)==LC_UNKNOWN && highest==65);
        assert(nf_receipt(&f,l0,1,digest,&receipt_gen,&highest,0)==NF_RECEIPT_RETIRED);
        assert(state_of(l0,2,digest,&highest)==LC_COMMITTED);
        assert(state_of(l0,66,digest,&highest)==LC_FAILED);
        assert(!efs_begin(&f,"/work"));
        assert(nf_receipt_stage(&f,l0,1,digest,0)==NF_RECEIPT_LIMIT);
        efs_discard(&f);
    }

    /* A receipt file that cannot be decoded never licenses a retry. */
    assert(!efs_begin(&f,"/"));
    assert(!efs_replace(&f,"/system/native-fs-receipts","bad",3));
    assert(!efs_commit(&f,0,0));
    restart();
    assert(efs_generation(&f)==gen+1 && efs_lineage_current(&f,l0));
    assert(nf_receipt(&f,l0,65,digest,&receipt_gen,&highest,0)==NF_RECEIPT_STORAGE);
    assert(state_of(l0,65,digest,&highest)==LC_UNKNOWN);
    const unsigned ops=operation;
    assert(!efs_begin(&f,"/work"));
    assert(nf_receipt_stage(&f,l0,65,digest,0)==NF_RECEIPT_STORAGE);
    efs_discard(&f);
    assert(operation==ops);
    puts("Lifecycle cold receipts: drafts do not publish; retired and unreadable outcomes stay unknown PASS");
}
/* A sealed draft that fills the whole window must still publish. The
   receipt ledger joins it with pages an ordinary write can never take. */
static void full_draft(void) {
    enum { FILES=4, EACH=EFS_RAM_PAGES/FILES };
    static uint8_t page[EFS_BLOCK], back[EFS_BLOCK];
    static efs_service svc;
    uint8_t digest[32];
    memset(digest,0x5a,sizeof(digest));
    format_random_ids();
    /* The ledger at its largest, so that it needs every reserved page. */
    for(uint64_t id=1;id<=64;id++) {
        stage_receipted(l0,id,digest);
        assert(!efs_commit(&f,0,0));
    }
    efs_info ledger;
    assert(!efs_stat(&f,0,0,"/system/native-fs-receipts",&ledger) && ledger.size==NF_LEDGER_BYTES);
    const uint64_t before=efs_generation(&f);
    es_bind(&svc,&f);
    es_transaction tx={0};
    es_version none={0};
    assert(!es_grant(&svc,7,"/work",0) && !es_begin(&svc,7,&tx));
    es_object object={0};
    char path[]="/work/full0";
    for(unsigned i=0;i<FILES;i++) {
        path[10]=(char)('0'+i);
        assert(!es_create(&svc,7,tx,path,EFS_FILE) && !es_open(&svc,7,tx,none,path,&object));
        for(unsigned j=0;j<EACH;j++) {
            memset(page,(int)(i*EACH+j+1),sizeof(page));
            assert(!es_write(&svc,7,object,(uint64_t)j*EFS_BLOCK,page,sizeof(page)));
        }
    }
    /* The window is full: neither kind of write reaches the reserve, and
       a refusal leaves the draft as it was. */
    assert(es_write(&svc,7,object,(uint64_t)EACH*EFS_BLOCK,"x",1)==ES_LIMIT);
    assert(!es_create(&svc,7,tx,"/work/over",EFS_FILE) && !es_open(&svc,7,tx,none,"/work/over",&object));
    assert(es_replace(&svc,7,object,"x",1)==ES_LIMIT);
    assert(!es_seal(&svc,7,tx));
    assert(nf_receipt_stage(&f,l0,65,digest,0)==NF_RECEIPT_OK);
    assert(!es_publish(&svc,7,tx,0,0));
    restart();
    uint64_t highest;
    assert(efs_generation(&f)==before+1 && state_of(l0,65,digest,&highest)==LC_COMMITTED);
    for(unsigned i=0;i<FILES;i++) for(unsigned j=0;j<EACH;j++) {
        size_t got;
        path[10]=(char)('0'+i);
        memset(page,(int)(i*EACH+j+1),sizeof(page));
        assert(!efs_read(&f,0,path,(uint64_t)j*EFS_BLOCK,back,sizeof(back),&got) &&
               got==sizeof(back) && !memcmp(page,back,sizeof(back)));
    }
    puts("Lifecycle full draft: every draft page and a full receipt ledger publish as one generation PASS");
}
int main(void) {
    full_draft();
    bindings();
    capabilities();
    volume_service();
    operations();
    rolled_back();
    legacy_ledgers();
    stale_draft();
    stale_version();
    stale_writer();
    rebind_writer();
    receipt_restart_states();
    return 0;
}
