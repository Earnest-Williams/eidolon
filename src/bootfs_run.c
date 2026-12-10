#include "bootfs.h"
#include "clock.h"
#include "entropy.h"
#include "handoff.h"
#include "serial.h"
#include "watchdog.h"
#include "x86_io.h"
#include "../portable/vm.h"

static efs fs;
static ent_state bootfs_entropy;
static uint8_t image[TW_IMAGE_SECTORS*TW_SECTOR],capsule[BOOTFS_CAPSULE];
static const uint8_t new_payload[]={'E','I','D',1,1,5,1,0x62,0x36,4,0xff};
static const uint8_t later_payload[]={'E','I','D',1,1,5,1,0x03,0x99,4,0xff};
/* Each full replacement needs one block and one extent; the checkpoint
   and pin only use pre-reserved metadata. */
_Static_assert(sizeof(new_payload)<=EFS_BLOCK && sizeof(later_payload)<=EFS_BLOCK,
               "boot-history space preflight assumes one block per capsule");
static uint8_t config[TW_SECTOR];
/* The trial kernel publishes EidolonFS generations, so on a volume with
   timestamps it must stamp them. It reads the real-time clock at each
   commit rather than calibrating a TSC: a date to the second, at no boot
   cost. 0 (unknown) when the RTC holds no valid date. */
static uint64_t rtc_ns(void *ctx) {
    (void)ctx;
    int64_t s;
    if(!clk_rtc_unix(clk_century_index(eidolon_rtc_century),&s,0) || s<0 ||
       (uint64_t)s>UINT64_MAX/UINT64_C(1000000000)) return 0;
    return (uint64_t)s*UINT64_C(1000000000);
}
static _Noreturn void stop(const char *why) {
    serial_write("EIDOLON_BOOTFS_STOP "); serial_write(why); serial_write("\n");
    eidolon_park();
}
static void check(int ok,const char *why) { if(!ok) stop(why); }
static void copy(uint8_t *a,const uint8_t *b,unsigned n) {
    for(unsigned i=0;i<n;i++) a[i]=b[i];
}
static int blank(const uint8_t *b,unsigned n) {
    unsigned or=0; while(n--) or|=*b++; return or==0;
}
static const uint8_t *rd(const txn_fixture *b,unsigned at) {
    check(b->io(b->device,TXN_IN,at),"read"); return b->sector;
}
static void wr(const txn_fixture *b,unsigned at) {
    check(!b->readonly && b->io(b->device,TXN_OUT,at),"write");
}
static void flush(const txn_fixture *b) {
    check(b->io(b->device,TXN_FLUSH,0),"flush");
}
static _Noreturn void reset(void) {
    x86_out8(0xcf9,0x06); stop("reset");
}
static int cut_archive(void * unused) {
    (void)unused; stop("cut-before-pin-publication");
}
static int equal(const struct trial_pair *a,const struct trial_pair *b) {
    return a->generation==b->generation &&
        tw_bytes_equal(a->build,b->build,32) && tw_bytes_equal(a->state,b->state,32);
}
/* The exclusive native maintenance path sees both recoverable journals.
   Neither history nor a referenced, unreadable binding is guessed away. */
static int keep_pair(const txn_fixture *boot,const struct trial_pair *pair,efs_pin *keep) {
    if(pair->generation<1 || pair->generation>2 ||
       !boot->io(boot->device,TXN_IN,TW_STATE+(unsigned)pair->generation-1)) return 0;
    const uint8_t *b=boot->sector;
    struct bootfs_binding bind;
    uint8_t hash[32];
    tw_hash(b,TW_SECTOR,hash);
    if(!tw_bytes_equal(hash,pair->state,32) || tw_read64(b)!=pair->generation ||
       !bootfs_decode(b,&bind) || !bootfs_verify(&fs,&bind,capsule)) return 0;
    copy((uint8_t *)keep,(const uint8_t *)&bind.pin,sizeof(*keep));
    return 1;
}
static int retire_requested(const txn_fixture *boot,const struct trial_options *loaded,
                            const uint8_t expected[16]) {
    struct trial_selection record[2];
    uint64_t seq[2]={0,0};
    efs_pin keep[4],target;
    size_t count=0;
    const char *denied="journal";
    for(unsigned i=0;i<2;i++) {
        if(!boot->io(boot->device,TXN_IN,TW_JOURNAL+i) ||
           (!tw_load_record(boot->sector,i,&seq[i],&record[i]) && !blank(boot->sector,TW_SECTOR)))
            goto refuse;
    }
    unsigned newest=seq[1]>seq[0];
    if(!seq[newest] || seq[newest^1]!=seq[newest]-1 ||
       record[newest].phase!=TRIAL_NONE || loaded->attempt ||
       !equal(&loaded->pair,&record[newest].confirmed)) goto refuse;
    for(unsigned i=0;i<2;i++)
        if(seq[i] && !trial_selection_valid(&record[i])) goto refuse;
    denied="binding";
    for(unsigned i=0;i<2;i++) if(seq[i]) {
        if(!keep_pair(boot,&record[i].confirmed,&keep[count++])) goto refuse;
        if(record[i].phase!=TRIAL_NONE &&
           !keep_pair(boot,&record[i].candidate,&keep[count++])) goto refuse;
    }
    target.gen=tw_read64(config+72);
    copy(target.uuid,expected,16);
    copy(target.digest,config+80,32);
    efs_rc rc=efs_retire_pin(&fs,&target,keep,count);
    if(rc) {
        denied=rc==EFS_DENIED?"protected":rc==EFS_STALE?"stale":
               rc==EFS_UNSUPPORTED?"unsupported":"filesystem";
        goto refuse;
    }
    serial_write("EIDOLON_BOOTFS_RETIRED generation="); serial_hex_width(target.gen,4);
    serial_write("\n"); return 1;
refuse:
    serial_write("EIDOLON_BOOTFS_RETIRE_REFUSE "); serial_write(denied);
    serial_write("\n"); return 0;
}
struct arm_trial { const txn_fixture *boot; unsigned fault, armed; };
static int arm_trial_before_write(void *ctx) {
    struct arm_trial *arm=ctx;
    const txn_fixture *boot=arm->boot;
    for(unsigned j=0;j<TW_SECTOR;j++) boot->sector[j]=0;
    boot->sector[0]=1;
    wr(boot,BOOTFS_ONCE); flush(boot);
    arm->armed=1;
    if(arm->fault==BOOTFS_CUT_ARM) stop("cut-after-arm-before-data");
    return 1;
}
static void stage(const txn_fixture *boot,const struct trial_options *loaded,unsigned fault) {
    struct trial_selection records[2],next;
    uint64_t seq[2]={0,0};
    for(unsigned i=0;i<2;i++) {
        const uint8_t *r=rd(boot,TW_JOURNAL+i);
        check(tw_load_record(r,i,&seq[i],&records[i]) || blank(r,TW_SECTOR),"journal");
    }
    unsigned i=seq[1]>seq[0];
    check(seq[i] && seq[i^1]==seq[i]-1 &&
          records[i].phase==TRIAL_NONE && equal(&loaded->pair,&records[i].confirmed),"stage-base");
    check(loaded->slot==0 && EIDOLON_OS_BUILD==1,"stage-slot");
    const unsigned len=tw_read32(config+12);
    check(len && len<=sizeof(image),"image-length");
    unsigned n=(len+TW_SECTOR-1)/TW_SECTOR;
    for(unsigned j=0;j<n;j++)
        copy(image+j*TW_SECTOR,rd(boot,TW_IMAGE+TW_IMAGE_SECTORS+j),TW_SECTOR);
    struct trial_pair candidate;
    candidate.generation=2;
    tw_hash(image,len,candidate.build);
    check(tw_bytes_equal(candidate.build,config+32,32),"supplied-image-digest");
    /* A read-only mount or a full catalog cannot start staging.
       Leave the one-shot marker clear so an operator can remove the blocker. */
    if(!efs_pin_available(&fs)) {
        serial_write("EIDOLON_BOOTFS_REFUSE pin-capacity-or-readonly\n");
        return;
    }
    /* Pending, Spent and settlement must all fit, as must the candidate,
       live replacement and checkpoint generations. */
    if(boot->readonly || seq[i]>UINT64_MAX-3 || records[i].attempt==UINT64_MAX) {
        serial_write("EIDOLON_BOOTFS_REFUSE journal-readonly-or-counter-limit\n");
        return;
    }
    if(efs_generation(&fs)>UINT64_MAX-3) {
        serial_write("EIDOLON_BOOTFS_REFUSE filesystem-generation-limit\n");
        return;
    }
    /* Staging is exclusive. The candidate consumes one currently free block;
       adding its pin introduces no other data blocks. The same-path full
       replacement needs one more block and can't grow the extent count.
       Both commits write new metadata, and the pinned roots keep the old. */
    if(!efs_has_free_data_blocks(&fs,2+2*EFS_COMMIT_METADATA)) {
        serial_write("EIDOLON_BOOTFS_REFUSE staging-data-space\n");
        return;
    }
    /* Detected rollback needs a fresh lineage before a write can publish.
       Fail before consuming the one-shot latch; keep the latch before
       writes once staging starts, so interrupted trials still do not repeat. */
    if(efs_view_may_be_rolled_back(&fs)) {
        uint8_t lineage[16];
        if(ent_detect(&bootfs_entropy)==ENT_OK)
            efs_set_entropy(&fs,ent_efs,&bootfs_entropy);
        if(efs_lineage(&fs,lineage,0)!=EFS_OK) {
            serial_write("EIDOLON_BOOTFS_REFUSE lineage-entropy\n");
            return;
        }
    }
    /* Finish validating the candidate draft before spending the attempt.
       The callback fences the latch before the first filesystem write. */
    struct arm_trial arm={boot,fault,0};
    efs_rc rc=efs_begin(&fs,"/system");
    if(!rc) rc=efs_replace(&fs,BOOTFS_PATH,new_payload,sizeof(new_payload));
    if(!rc) rc=efs_commit_before_write(&fs,arm_trial_before_write,&arm);
    if(!arm.armed) {
        efs_discard(&fs);
        serial_write("EIDOLON_BOOTFS_REFUSE candidate-preflight rc=");
        serial_hex_width(rc,2); serial_write("\n");
        return;
    }
    check(!rc,"candidate-data");
    struct bootfs_binding bind;
    check(!efs_pin_current(&fs,&bind.pin,fault==BOOTFS_CUT_ARCHIVE?cut_archive:0,0),"candidate-pin");
    bind.bytes=sizeof(new_payload);
    tw_hash(new_payload,bind.bytes,bind.hash);
    check(bootfs_verify(&fs,&bind,capsule),"candidate-proof");
    serial_write("EIDOLON_BOOTFS_PINNED generation="); serial_hex_width(bind.pin.gen,4);
    serial_write("\n");
    /* Move the live head far enough to retire both unpinned baseline/candidate
       roots, then verify the staged boot reads the explicit archived version. */
    check(!efs_begin(&fs,"/system") &&
          !efs_replace(&fs,BOOTFS_PATH,later_payload,sizeof(later_payload)) &&
          !efs_commit(&fs,0,0) && !efs_checkpoint(&fs),"move-live-head");
    check(bootfs_verify(&fs,&bind,capsule),"retained-candidate-proof");
    if(fault==BOOTFS_CUT_PIN) stop("cut-after-pin-before-pending");
    if(fault==BOOTFS_WRONG_ROOT) bind.pin.digest[0]^=1;
    if(fault==BOOTFS_WRONG_UUID) bind.pin.uuid[15]^=1;
    if(fault==BOOTFS_WRONG_CAPSULE) bind.hash[31]^=1;
    bootfs_encode(boot->sector,candidate.generation,&bind);
    tw_hash(boot->sector,TW_SECTOR,candidate.state);
    wr(boot,TW_STATE+1); flush(boot);
    uint8_t actual[32];
    tw_hash(rd(boot,TW_STATE+1),TW_SECTOR,actual);
    check(tw_bytes_equal(actual,candidate.state,32),"binding-readback");
    check(trial_stage(&records[i],&candidate,&next),"trial-stage");
    uint64_t target=seq[i]+1;
    tw_store_record(boot->sector,target,&next);
    if(fault==BOOTFS_TORN_PENDING) boot->sector[TW_SECTOR-1]^=0xa5;
    wr(boot,TW_JOURNAL+(unsigned)(target&1u)); flush(boot);
    serial_write("EIDOLON_BOOTFS_PENDING\n");
    if(fault==BOOTFS_CUT_PENDING || fault==BOOTFS_TORN_PENDING) stop("cut-after-pending");
    reset();
}
void bootfs_run(const txn_fixture *boot,efs_device storage,const uint8_t expected[16],
                const struct trial_options *o) {
    check(o && o->magic==TW_OPTIONS_MAGIC && o->pair.generation==EIDOLON_OS_BUILD &&
          o->slot==EIDOLON_OS_BUILD-1 && (!o->attempt || EIDOLON_OS_BUILD==2),"handoff");
    const uint8_t *state=rd(boot,TW_STATE+(unsigned)o->slot);
    uint8_t hash[32];
    struct bootfs_binding bind;
    tw_hash(state,TW_SECTOR,hash);
    check(tw_bytes_equal(hash,o->pair.state,32) && tw_read64(state)==o->pair.generation &&
          bootfs_decode(state,&bind) && tw_bytes_equal(bind.pin.uuid,expected,16),"native-binding");
    check(!efs_mount_expected(&fs,storage,expected) && bootfs_verify(&fs,&bind,capsule),"native-version");
    efs_set_clock(&fs,rtc_ns,0);
    serial_write("EIDOLON_BOOTFS_RUNNING os="); serial_hex_width(o->pair.generation,1);
    serial_write(" pinned="); serial_hex_width(bind.pin.gen,4);
    serial_write(" live="); serial_hex_width(efs_generation(&fs),4);
    serial_write(o->attempt?" trial=1\n":" trial=0\n");
    const struct eid_port host={EID_PORT_CONSOLE,serial_put_checked,0};
    check(eid_port_execute(capsule,bind.bytes,&host)==EID_PORT_OK,"native-capsule");
    serial_write("EIDOLON_BOOTFS_EXECUTED\n");
    copy(config,rd(boot,TW_CONFIG),TW_SECTOR);
    unsigned fault=config[17];
    check(fault<=BOOTFS_CUT_ARM,"fault");
    if(o->attempt) {
        if(fault==BOOTFS_FAIL_HEALTH) stop("injected-pre-health");
        tw_store_health(boot->sector,o->attempt,&o->pair);
        wr(boot,TW_HEALTH); flush(boot);
        check(watchdog_disarm(),"watchdog-disarm");
        serial_write("EIDOLON_BOOTFS_HEALTH\n");
        reset();
    }
    if(tw_bytes_equal(config+64,(const uint8_t *)"RETIRE37",8) &&
       (!config[18] || blank(rd(boot,BOOTFS_ONCE),TW_SECTOR)) &&
       !retire_requested(boot,o,expected)) {
        serial_write("EIDOLON_BOOTFS_STABLE\n"); return;
    }
    if(EIDOLON_OS_BUILD==1 && config[18] && blank(rd(boot,BOOTFS_ONCE),TW_SECTOR))
        stage(boot,o,fault);
    serial_write("EIDOLON_BOOTFS_STABLE\n");
}
