#include "broker.h"
#ifdef EIDOLON_BROKER_FILES
#include "broker_files.h"
#endif
#ifdef EIDOLON_NATIVE_BROKER
#include "frame_seed.h"
#endif
#include "../src/handoff.h"
#include "../src/nvme.h"
#include "../src/serial.h"
#include "../src/entropy.h"
#include "../src/lifecycle.h"

#ifndef EIDOLON_BROKER_FILES
#define LEDGER "/system/broker-ledger"
enum { OLD_RECORD=24, RECORD=40, MAX_RECEIPTS=64 };
static const char ledger_tag[]="EIDBRK2", ledger_old_tag[]="EIDBRK1";
#endif
static efs *fs;
static unsigned attached;
static efs_device disk;
static uint8_t volume[16];
#if defined(EIDOLON_BROKER_MULTI) && !defined(EIDOLON_NATIVE_BROKER)
enum { B_SERVICE_LANES=2 };
#else
enum { B_SERVICE_LANES=1 };
#endif
#ifndef EIDOLON_BROKER_SERVICE_ONLY
#ifdef EIDOLON_BROKER_MULTI
static b_task clients[2]
#ifdef EIDOLON_BROKER_CLIENT_LEASES
    ={{.frame_owner=1},{.frame_owner=2}}
#endif
    ;
static unsigned waiting[2],halted[2];
#else
static b_task clients[1];
#endif
static unsigned client_ticks[B_SERVICE_LANES];
static unsigned client_traps[B_SERVICE_LANES];
static unsigned output_left[B_SERVICE_LANES];
extern uint8_t gu_blob_start[],gu_blob_end[];
#endif
static b_task slots[2]
#if defined(EIDOLON_NATIVE_BROKER)
    ={{.frame_owner=FRAME_SEED_BROKER_BASE+3},{.frame_owner=FRAME_SEED_BROKER_BASE+4}}
#elif defined(EIDOLON_BROKER_CLIENT_LEASES)
    ={{.frame_owner=3},{.frame_owner=4}}
#endif
    ;
typedef struct {
    uint8_t lineage[16];
    uint64_t space;
    unsigned bound,writable;
} broker_scope;
static broker_scope scopes[B_SERVICE_LANES];
#ifndef EIDOLON_GUEST_NATIVE
static ent_state broker_entropy;
#endif
static unsigned service_online=1, receipt_recheck;
#ifndef EIDOLON_NATIVE_BROKER
static _Alignas(4096) uint8_t image[3][16384];
static unsigned pages[3];
#endif
static unsigned active_slot, active_image=1;
static uint64_t epoch=1;
#ifndef EIDOLON_BROKER_FILES
static uint8_t ledger[8+MAX_RECEIPTS*RECORD];
#endif
extern const uint8_t b_first[],b_first_end[],b_next[],b_next_end[],b_bad[],b_bad_end[];

static void copy(void *out,const void *in,size_t n) {
    volatile uint8_t *d=out; const uint8_t *s=in;
    for(size_t i=0;i<n;i++) d[i]=s[i];
}
static int equal(const void *a,const void *b,size_t n) {
    const uint8_t *x=a,*y=b;
    for(size_t i=0;i<n;i++) if(x[i]!=y[i]) return 0;
    return 1;
}
#ifndef EIDOLON_BROKER_FILES
static uint64_t get(const uint8_t *p) {
    uint64_t v=0;
    for(unsigned i=0;i<8;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static void put(uint8_t *p,uint64_t v) {
    for(unsigned i=0;i<8;i++) p[i]=(uint8_t)(v>>(8*i));
}
#endif
_Static_assert(sizeof(b_message)<=4096,"resident mailbox accesses only its first frame");
static b_message *box(b_task *t) { return (b_message *)(void *)t->mail; }
static void notice(const char *s,unsigned version,uint64_t generation) {
    serial_write(s); serial_write(" image="); serial_hex_width(version,2);
    serial_write(" epoch="); serial_hex_width(generation,4); serial_write("\n");
}
#ifdef EIDOLON_NATIVE_BROKER
/* These bytes stay in the resident's linked image. Only an admitted
   service slot gets a separately mapped RX copy. */
static const struct { const uint8_t *first,*end; } images[]={
    {b_first,b_first_end}, {b_next,b_next_end}, {b_bad,b_bad_end}
};
static size_t image_size(unsigned version) {
    return (uintptr_t)images[version-1].end-(uintptr_t)images[version-1].first;
}
static int service_enter(b_task *task,unsigned version,unsigned *ticks) {
    (void)version;
    return b_enter(task,ticks);
}
#else
static unsigned load(unsigned at,const uint8_t *src,const uint8_t *end) {
    size_t n=(uintptr_t)end-(uintptr_t)src;
    if(!n || n>sizeof(image[0])) return 0;
    copy(image[at],src,n); return (unsigned)((n+4095)/4096);
}
static int service_enter(b_task *task,unsigned version,unsigned *ticks) {
    return b_enter(task,image[version-1],pages[version-1],ticks);
}
#endif
#ifndef EIDOLON_BROKER_FILES
static int ledger_load(size_t *n,uint64_t *total) {
    *n=0; *total=0;
    efs_info info;
    int rc=efs_stat(fs,0,0,LEDGER,&info);
    if(rc==EFS_MISSING) { copy(ledger,ledger_tag,8); *n=8; return 1; }
    if(rc || info.kind!=EFS_FILE || info.size<8 || info.size>sizeof(ledger)) return 0;
    rc=efs_read(fs,0,LEDGER,0,ledger,(size_t)info.size,n);
    if(rc || *n!=info.size) return 0;
    const size_t width=equal(ledger,ledger_tag,8)?RECORD:
                       equal(ledger,ledger_old_tag,8)?OLD_RECORD:0;
    if(!width || (*n-8)%width || (*n-8)/width>MAX_RECEIPTS) return 0;
    const size_t count=(*n-8)/width;
    if(width!=RECORD) {
        for(size_t i=count;i>0;i--) {
            uint8_t *out=ledger+8+(i-1)*RECORD;
            const uint8_t *in=ledger+8+(i-1)*width;
            for(size_t j=width;j>0;j--) out[j-1]=in[j-1];
            for(size_t j=width;j<RECORD;j++) out[j]=0;
        }
        copy(ledger,ledger_tag,8);
    }
    *n=8+count*RECORD;
    for(size_t i=8;i<*n;i+=RECORD) {
        uint64_t id=get(ledger+i),delta=get(ledger+i+8);
        if(!id || id>65535 || !delta || delta>65535 || UINT64_MAX-*total<delta) return 0;
        for(size_t j=8;j<i;j+=RECORD) if(get(ledger+j)==id &&
            equal(ledger+j+OLD_RECORD,ledger+i+OLD_RECORD,16)) return 0;
        *total+=delta;
        if(get(ledger+i+16)!=*total) return 0;
    }
    return 1;
}
static unsigned stage(size_t n,uint64_t id,uint64_t delta,uint64_t value,const uint8_t lineage[16]) {
    if(!efs_lineage_current(fs,lineage)) return B_RESYNC;
    if(n>sizeof(ledger)-RECORD) return B_LIMIT;
    put(ledger+n,id); put(ledger+n+8,delta); put(ledger+n+16,value);
    copy(ledger+n+OLD_RECORD,lineage,16);
    int rc=efs_begin(fs,"/system");
    if(!rc) {
        rc=efs_create(fs,LEDGER,EFS_FILE);
        if(!rc || rc==EFS_EXISTS) rc=efs_replace(fs,LEDGER,ledger,n+RECORD);
        if(rc) efs_discard(fs);
    }
    return rc?B_STORAGE:B_OK;
}
#endif
static unsigned commit(void) {
    int rc=efs_commit(fs,0,0);
    if(rc) efs_discard(fs);
    return rc?B_STORAGE:B_OK;
}
#ifdef EIDOLON_BROKER_FLUSH_FIXTURE
/* Only linked into dedicated test images. An I/O failure can happen
   before publication or after the disk has persisted it. In both cases
   refuse the next durability fence before allowing recovery. */
enum { fixture_cut=EIDOLON_BROKER_FLUSH_FIXTURE+1 };
static unsigned fixture_flushes;
static int fixture_flush(void *ctx) {
    ++fixture_flushes;
    if(fixture_flushes==fixture_cut+1) {
        serial_write("EIDOLON_BROKER_FIXTURE recovery-flush-failed\n");
        return 0;
    }
    if(fixture_cut==2 && fixture_flushes==fixture_cut) {
        serial_write("EIDOLON_BROKER_FIXTURE prepare-flush-failed\n");
        return 0;
    }
    int ok=disk.flush(ctx);
    if(ok && fixture_cut==3 && fixture_flushes==fixture_cut) {
        serial_write("EIDOLON_BROKER_FIXTURE publication-ack-lost\n");
        return 0;
    }
    return ok;
}
#endif
#if EIDOLON_NVME_RESET_FIXTURE == 4
static unsigned fixture_reset_flushes, fixture_probe_failed;
static int fixture_reset_flush(void *ctx) {
    if(++fixture_reset_flushes==4) {
        serial_write("EIDOLON_NVME_FIXTURE post-reset-fence-refused\n");
        return 0;
    }
    return disk.flush(ctx);
}
#endif
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST && !defined(EIDOLON_NATIVE_BROKER_FS)
/* Only the opt-in test journal uses this view. The next query remounts
   with its newest root damaged in the read buffer, without touching disk. */
static unsigned fixture_lineage_pending;
static uint64_t fixture_lost_root;
void b_service_fixture_lose_root(void) { fixture_lineage_pending=1; }
static int fixture_lineage_read(void *ctx,uint64_t block,void *out) {
    if(!disk.read(ctx,block,out)) return 0;
    if(block==fixture_lost_root) ((uint8_t *)out)[200]^=1;
    return 1;
}
#endif
static int reopen(void) {
    efs_device d=disk;
    if(!nvme_volume_recover(&disk)) return 0;
#ifdef EIDOLON_BROKER_FLUSH_FIXTURE
    if(!d.flush) return 0;
    d.flush=fixture_flush;
#elif EIDOLON_NVME_RESET_FIXTURE == 4
    if(!d.flush) return 0;
    d.flush=fixture_reset_flush;
#endif
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST && !defined(EIDOLON_NATIVE_BROKER_FS)
    if(fixture_lineage_pending==2) d.read=fixture_lineage_read;
#endif
    efs_rc rc=efs_mount_expected(fs,d,volume);
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST && !defined(EIDOLON_NATIVE_BROKER_FS)
    if(fixture_lineage_pending==2) {
        fixture_lineage_pending=0;
        fs->dev.read=fs->held.read=disk.read;
    }
#endif
    if(rc!=EFS_OK) return 0;
#ifdef EIDOLON_GUEST_NATIVE
    gk_bind_storage(fs);
#else
    efs_set_entropy(fs,broker_entropy.status==ENT_OK?ent_efs:0,&broker_entropy);
#endif
    return !nvme_volume_needs_recovery(&disk);
}
static int probe(b_task *task,unsigned version) {
#ifdef EIDOLON_NATIVE_BROKER
    if(!b_start(task,images[version-1].first,image_size(version))) return 0;
#else
    b_start(task);
#endif
    b_message *m=box(task);
    m->op=B_PROBE;
    unsigned ticks=B_CPU_TICKS;
    const int vector=service_enter(task,version,&ticks);
    if(vector!=128 || task->frame.rax!=B_REPLY || m->rc!=B_OK || m->value!=43) {
        /* What the service did, so a failure seen only on another
           machine (KVM, first run 23 December 2026) can be read from its
           serial log rather than guessed. */
        uint64_t cr2;
        __asm__ volatile("mov %%cr2,%0":"=r"(cr2));
        serial_write("EIDOLON_BROKER_PROBE_FAIL version="); serial_hex_width(version,2);
        serial_write(" vector="); serial_hex_width((unsigned)vector,2);
        serial_write(" ticks-left="); serial_hex(ticks);
        serial_write(" timer-armed="); serial_hex(b_timer_trace[0]);
        serial_write(" timer-armed-read="); serial_hex(b_timer_trace[1]);
        serial_write(" timer-current="); serial_hex(b_timer_trace[2]);
        serial_write(" timer-irr-isr-before="); serial_hex(b_timer_trace[3]);
        serial_write(" timer-last-vector="); serial_hex(b_timer_trace[4]);
        serial_write(" rax="); serial_hex(task->frame.rax);
        serial_write(" rip="); serial_hex(task->frame.rip);
        serial_write(" error="); serial_hex(task->frame.error);
        serial_write(" cs="); serial_hex(task->frame.cs);
        serial_write(" flags="); serial_hex(task->frame.flags);
        serial_write(" rsp="); serial_hex(task->frame.rsp);
        serial_write(" cr2="); serial_hex(cr2);
        serial_write(" rc="); serial_hex(m->rc);
        serial_write(" value="); serial_hex(m->value);
        serial_write("\n");
        return 0;
    }
#if EIDOLON_NVME_RESET_FIXTURE == 4
    if(receipt_recheck && !fixture_probe_failed) {
        fixture_probe_failed=1;
        serial_write("EIDOLON_NVME_FIXTURE post-reset-probe-refused\n");
        return 0;
    }
#endif
    uint64_t total;
#if defined(EIDOLON_NATIVE_BROKER_FS)
    efs_info info;
    if(efs_stat(fs,0,0,"/",&info) || info.kind!=EFS_DIR) {
        serial_write("EIDOLON_BROKER_SCOPE_PROBE_REFUSED\n"); return 0;
    }
    total=efs_generation(fs);
#elif defined(EIDOLON_BROKER_FILES)
    if(!bf_probe(fs,B_SERVICE_LANES,&total)) {
        serial_write("EIDOLON_BROKER_SCOPE_PROBE_REFUSED\n"); return 0;
    }
#else
    size_t n;
    if(!ledger_load(&n,&total)) return 0;
#endif
    m->op=B_READ; m->rc=B_REFUSED; m->value=total;
    /* Candidate has no authorization to stage or publish in this path. */
    return service_enter(task,version,&ticks)==128 &&
        task->frame.rax==B_REPLY && m->rc==B_OK && m->value==total;
}
/* Stopping a leased task must not allocate its replacement. An inactive
   slot reacquires backing only when probe actually starts it again. */
static void service_stop(b_task *task) {
#ifdef EIDOLON_BROKER_CLIENT_LEASES
    b_stop(task);
#else
    b_start(task);
#endif
}
static unsigned swap(unsigned version) {
    if(version<1 || version>3 || epoch==UINT64_MAX) return B_REFUSED;
    b_task *candidate=&slots[1-active_slot];
    if(!probe(candidate,version)) {
        service_stop(candidate);
        notice("EIDOLON_BROKER_REJECT kept",active_image,epoch);
        return B_REFUSED;
    }
    service_stop(&slots[active_slot]);
    active_slot=1-active_slot; active_image=version; ++epoch; service_online=1;
    notice("EIDOLON_BROKER_SWITCH",active_image,epoch);
    return B_OK;
}
#if defined(EIDOLON_NATIVE_BROKER_FS) && EIDOLON_NATIVE_BROKER_TEST
void b_service_fixture_swap(unsigned version) { (void)swap(version); }
#endif
static void fence_broker(void) {
    if(receipt_recheck) return;
    receipt_recheck=1;
    service_online=0;
    service_stop(&slots[active_slot]);
}
static int receipts_ready(void) {
    int reset=nvme_volume_needs_recovery(&disk);
    if(reset) fence_broker();
    if(!receipt_recheck) return efs_generation(fs)!=0;
    /* Do bounded recovery work on a new request, not inside publication.
       Never consult an uncertain receipt or repeat the interrupted write. */
    if((reset || !efs_generation(fs)) && !reopen()) return 0;
#ifdef EIDOLON_BROKER_MULTI
    if(!bf_same_namespaces(fs)) return 0;
#endif
    /* Probe from the fenced volume and invalidate old handles via epoch. */
    if(swap(active_image)!=B_OK) return 0;
    receipt_recheck=0;
    return 1;
}
static void recover(int vector) {
    serial_write("EIDOLON_BROKER_STOP vector="); serial_hex_width((unsigned)vector,2);
    serial_write("\n");
    service_stop(&slots[active_slot]);
    service_online=0;
    if(nvme_volume_needs_recovery(&disk)) fence_broker();
    if(receipt_recheck || swap(active_image)) serial_write("EIDOLON_BROKER_NO_FALLBACK\n");
}
static uint64_t scope_space(unsigned lane) {
#ifdef EIDOLON_BROKER_MULTI
    return bf_namespace(lane);
#else
    (void)lane;
    return 0;
#endif
}
#ifdef EIDOLON_BROKER_MULTI
enum { SCOPE_LEN=B_SCOPE_TEXT };
#else
enum { SCOPE_LEN=32 };
#endif
static int hex_digit(unsigned c) {
    if(c>='0' && c<='9') return (int)(c-'0');
    c|=32;
    return c>='a' && c<='f'?(int)(c-'a'+10):-1;
}
static int scope_parse(broker_scope *s,const b_message *req) {
    if(req->n!=SCOPE_LEN) return 0;
    for(unsigned i=0;i<16;i++) {
        int a=hex_digit(req->data[2*i]),b=hex_digit(req->data[2*i+1]);
        if(a<0 || b<0) return 0;
        s->lineage[i]=(uint8_t)(a*16+b);
    }
#ifdef EIDOLON_BROKER_MULTI
    if(req->data[32]!='.') return 0;
    for(unsigned i=33;i<SCOPE_LEN;i++) {
        int d=hex_digit(req->data[i]);
        if(d<0) return 0;
        s->space=(s->space<<4)|(unsigned)d;
    }
    if(!s->space) return 0;
#endif
    return 1;
}
static void scope_reply(b_message *out,const broker_scope *s) {
    const char hex[]="0123456789abcdef";
    for(unsigned i=0;i<16;i++) {
        out->data[2*i]=(uint8_t)hex[s->lineage[i]>>4];
        out->data[2*i+1]=(uint8_t)hex[s->lineage[i]&15];
    }
#ifdef EIDOLON_BROKER_MULTI
    out->data[32]='.';
    for(unsigned i=0;i<16;i++) out->data[33+i]=(uint8_t)hex[(s->space>>(60-4*i))&15];
#endif
    out->n=SCOPE_LEN;
}
static void forget(unsigned lane) {
    scopes[lane].bound=scopes[lane].writable=0;
#ifdef EIDOLON_BROKER_FILES
    bf_revoke(lane);
#endif
}
static unsigned scope_request(unsigned lane,const b_message *req,b_message *out) {
    if(req->op==B_SCOPE) {
        if(scopes[lane].bound) scope_reply(out,&scopes[lane]);
        return B_OK;
    }
    broker_scope candidate={0};
    if(req->op==B_FRESH) {
        if(efs_lineage(fs,candidate.lineage,0)) return B_REFUSED;
        candidate.space=scope_space(lane);
    } else {
        if(!scope_parse(&candidate,req)) return B_REFUSED;
        /* Resume can bind query-only even if the current token cannot be drawn. */
    }
    candidate.bound=1;
    candidate.writable=efs_lineage_current(fs,candidate.lineage) &&
                       candidate.space==scope_space(lane);
    if(!scopes[lane].bound || scopes[lane].space!=candidate.space ||
       !equal(scopes[lane].lineage,candidate.lineage,16)) forget(lane);
    scopes[lane]=candidate;
    scope_reply(out,&scopes[lane]);
    return B_OK;
}
static unsigned route(unsigned lane,const b_message *req,uint64_t *result,b_message *out) {
    (void)lane;
    out->n=0;
    /* An unresolved mount cannot answer even duplicate, absent or conflict queries. */
    if(!receipts_ready()) return B_STORAGE;
    if(req->op==B_SWAP) {
#ifdef EIDOLON_BROKER_MULTI
        return B_REFUSED; /* replacement is a supervisor operation */
#else
        if(req->id!=2 && req->id!=3) return B_REFUSED;
        unsigned rc=swap((unsigned)req->id); *result=epoch; return rc;
#endif
    }
    if(!service_online) return B_STORAGE;
    if(req->op==B_FRESH || req->op==B_RESUME || req->op==B_SCOPE)
        return scope_request(lane,req,out);
    broker_scope *scope=&scopes[lane];
    if((req->op==B_QUERY || req->op==B_ADD) && !scope->bound) return B_REFUSED;
    const int current=scope->bound && efs_lineage_current(fs,scope->lineage);
    if(!current || scope->space!=scope_space(lane)) scope->writable=0;
#ifdef EIDOLON_BROKER_FILES
    bf_plan plan;
    volatile uint8_t *zero=(volatile uint8_t *)&plan;
    for(size_t i=0;i<sizeof(plan);i++) zero[i]=0;
    unsigned expected=bf_prepare(fs,lane,epoch,req,&plan,scope->lineage,scope->space,
                                 current,scope->writable);
    if(expected!=B_OK && !(expected==B_ABSENT && req->op==B_QUERY)) return expected;
    const uint64_t value_in=plan.value, delta=req->n, proposal=plan.proposal;
    const unsigned existing=plan.existing, mutation=plan.mutation;
#else
    if(req->op!=B_OPEN && req->op!=B_READ && req->op!=B_ADD && req->op!=B_QUERY) return B_REFUSED;
    if((req->op==B_READ || req->op==B_ADD) && req->handle!=epoch)
        return req->op==B_ADD && !scope->writable?B_RESYNC:B_STALE;
    if((req->op==B_ADD || req->op==B_QUERY) && (!req->id || req->id>65535)) return B_REFUSED;
    if(req->op==B_ADD && (!req->delta || req->delta>65535 || req->fault>B_AFTER)) return B_REFUSED;
    size_t n;
    uint64_t total;
    if(!ledger_load(&n,&total)) return B_STORAGE;
    unsigned existing=0,expected=B_OK;
    uint64_t value=total;
    if(req->op==B_OPEN) value=epoch;
    else if(req->op==B_ADD || req->op==B_QUERY) {
        for(size_t i=8;i<n;i+=RECORD) if(get(ledger+i)==req->id &&
            equal(ledger+i+OLD_RECORD,scope->lineage,16)) {
            existing=1;
            value=get(ledger+i+16);
            if(req->op==B_ADD && get(ledger+i+8)!=req->delta) {
                if(!scope->writable) return B_RESYNC;
                expected=B_CONFLICT; value=0;
            }
            break;
        }
        if(!existing && req->op==B_QUERY) {
            if(lc_receipt(LC_RECEIPT_ABSENT,current)==LC_UNKNOWN) return B_RESYNC;
            expected=B_ABSENT; value=0;
        }
        if(!existing && req->op==B_ADD && !scope->writable) return B_RESYNC;
        /* B_QUERY takes no epoch handle: this is the stable client session's
           outcome channel, not a resurrected authority of the dead broker. */
    }
    const uint64_t value_in=value, delta=req->delta, proposal=total+delta;
    const unsigned mutation=req->op==B_ADD && !existing;
#endif
    b_task *task=&slots[active_slot];
    b_message *m=box(task);
    m->op=req->op; m->id=req->id; m->delta=delta; m->fault=req->op==B_ADD?req->fault:0;
    m->existing=existing; m->rc=expected; m->value=value_in;
#ifdef EIDOLON_BROKER_FILES
    m->n=plan.n;
    copy(m->data,plan.data,plan.n);
    uint64_t value=value_in;
#endif
    int staged=0,finished=0;
    unsigned ticks=B_CPU_TICKS;
    for(unsigned calls=0;calls<3;calls++) {
        int vec=service_enter(task,active_image,&ticks);
        if(vec!=128) {
            if(staged) {
                efs_discard(fs);
                serial_write("EIDOLON_BROKER_DRAFT_DISCARDED\n");
            } else if(finished && expected==B_OK)
                serial_write("EIDOLON_BROKER_COMMITTED_REPLY_LOST\n");
            recover(vec);
            return B_RETRY;
        }
        uint64_t op=task->frame.rax;
        if(mutation && !finished &&
           m->op==req->op && m->id==req->id && m->delta==delta && m->value==proposal) {
            if(op==B_STAGE && !staged) {
#ifdef EIDOLON_BROKER_FILES
                expected=bf_stage(fs,lane,req,&plan,scope->lineage,scope->space);
#else
                expected=stage(n,req->id,delta,m->value,scope->lineage);
#endif
                staged=expected==B_OK; finished=!staged;
            } else if(op==B_COMMIT && staged) {
                expected=commit();
                if(!efs_generation(fs)) {
                    /* Do not resume the service that saw the uncertain commit.
                       A later, fenced probe must establish a fresh service. */
                    fence_broker();
                    serial_write("EIDOLON_BROKER_PUBLICATION_UNKNOWN\n");
                    return B_RETRY;
                }
                staged=0; finished=1;
            } else break;
            value=expected==B_OK?m->value:0;
            m->rc=expected; m->value=value;
            continue;
        }
        if(op==B_REPLY && m->rc==expected && m->value==value &&
           (!mutation || finished)) {
#ifdef EIDOLON_BROKER_FILES
            if(expected==B_OK) {
                if(req->op==B_READ) {
                    /* A broker cannot synthesize or modify the returned file bytes. */
                    if(m->n!=plan.n) break;
                    size_t i=0;
                    while(i<plan.n && m->data[i]==plan.data[i]) ++i;
                    if(i!=plan.n) break;
                    copy(out->data,plan.data,plan.n); out->n=plan.n;
                }
                bf_complete(lane,epoch,req,&plan);
            }
#endif
            *result=value; return expected;
        }
        break;
    }
    if(staged) efs_discard(fs);
    recover(128);
    return B_RETRY;
}
int b_service_start(efs *storage,efs_device d,const uint8_t id[16]) {
    if(fs || !storage || !id) return 0;
    fs=storage;
    disk=d;
    copy(volume,id,sizeof(volume));
#ifndef EIDOLON_GUEST_NATIVE
    (void)ent_detect(&broker_entropy);
#endif
    if(!reopen()) return 0;
#ifdef EIDOLON_NATIVE_BROKER
    for(unsigned version=1;version<=3;version++) {
        const size_t size=image_size(version);
        if(!size || size>FP_NATIVE_BROKER_CODE_FRAMES*FP_BYTES) return 0;
    }
#else
    if(!(pages[0]=load(0,b_first,b_first_end)) || !(pages[1]=load(1,b_next,b_next_end)) ||
       !(pages[2]=load(2,b_bad,b_bad_end))) return 0;
#endif
#ifdef EIDOLON_BROKER_MULTI
    if(!bf_init(fs)) return 0;
#endif
    if(!probe(&slots[0],1)) { service_stop(&slots[0]); return 0; }
    attached=1;
    serial_write("EIDOLON_BROKER_ENDPOINT_READY caller-owned mount\n");
    return 1;
}
void b_service_request(unsigned lane,b_message *mailbox) {
    if(!mailbox) return;
    if(!attached || lane>=B_SERVICE_LANES) {
        mailbox->rc=attached?B_REFUSED:B_STORAGE;
        mailbox->value=mailbox->n=0;
        return;
    }
    b_message request;
    copy(&request,mailbox,sizeof(request));
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST && !defined(EIDOLON_NATIVE_BROKER_FS)
    if(fixture_lineage_pending==1 && request.op==B_QUERY && efs_generation(fs)>1 &&
       !receipt_recheck) {
        fixture_lost_root=1+fs->active;
        fixture_lineage_pending=2;
        fs->ready=0;
        fence_broker();
        serial_write("EIDOLON_BROKER_FIXTURE lineage-loss-remount\n");
    }
#endif
    uint64_t result=0;
    mailbox->rc=route(lane,&request,&result,mailbox);
    mailbox->value=result;
    if(nvme_volume_needs_recovery(&disk)) fence_broker();
}

#ifdef EIDOLON_NATIVE_BROKER
/* The resident owns the immutable filesystem request and the one return
   value. The service can forward or stop it, never invent a request, read
   Luau's memory, or independently retry an already forwarded operation. */
int b_service_fs_ready(void) {
    if(!attached) return 0;
    if(!efs_generation(fs) || nvme_volume_needs_recovery(&disk)) fence_broker();
    if(!receipts_ready()) return 0;
    /* A transiently failed replacement probe is not permanent at this
       endpoint. A later request can try one fresh probe, never a replay. */
    return service_online || swap(active_image)==B_OK;
}
int b_service_fs_begin(unsigned op,unsigned cut) {
    if(!b_service_fs_ready()) return 0;
    b_task *task=&slots[active_slot];
    b_message *m=box(task);
    m->op=B_FS_DISPATCH; m->id=op; m->rc=B_OK; m->fault=cut;
    unsigned ticks=B_CPU_TICKS;
    int vec=service_enter(task,active_image,&ticks);
    if(vec==128 && task->frame.rax==B_STAGE && m->op==B_FS_DISPATCH && m->id==op) return 1;
    recover(vec);
    return 0;
}
#if EIDOLON_NATIVE_BROKER_TEST && defined(EIDOLON_NATIVE_BROKER_FS)
void b_service_fs_fixture_stop(void) {
    fence_broker();
}
#endif
int b_service_fs_end(unsigned op,unsigned cut) {
    if(!service_online) return 0;
    if(!efs_generation(fs) || nvme_volume_needs_recovery(&disk)) { fence_broker(); return 0; }
    b_task *task=&slots[active_slot];
    b_message *m=box(task);
    unsigned ticks=B_CPU_TICKS;
    int vec=service_enter(task,active_image,&ticks);
    if(vec==128 && task->frame.rax==B_REPLY && m->op==B_FS_DISPATCH && m->id==op) return 1;
    if(cut) serial_write("EIDOLON_NATIVE_FS_BROKER_REPLY_LOST retained resident outcome\n");
    recover(vec);
    return 0;
}
void b_service_forget_handles(unsigned lane) {
    if(attached && lane<B_SERVICE_LANES) forget(lane);
}
#endif

#ifndef EIDOLON_BROKER_SERVICE_ONLY
static void new_input(unsigned lane) {
    client_ticks[lane]=B_CPU_TICKS;
    client_traps[lane]=B_INPUT_TRAPS;
    output_left[lane]=4096;
}
static int client_call_known(uint64_t op) {
    return op==B_LINE || op==B_OUTPUT || op==B_REQUEST || op==B_EXIT;
}
#ifdef EIDOLON_BROKER_MULTI
static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static void client_start(unsigned lane) {
    forget(lane);
    b_start(&clients[lane]);
    new_input(lane);
    waiting[lane]=halted[lane]=0;
}
static void client_notice(unsigned lane) {
    serial_write(lane?"EIDOLON_BROKER_CLIENT B namespace=":"EIDOLON_BROKER_CLIENT A namespace=");
    serial_hex(bf_namespace(lane)); serial_write("\n");
}
static void console(unsigned *lane) {
    char cmd[GU_LINE_BYTES];
    serial_write(*lane?"[B] ":"[A] "); serial_write("broker> ");
    unsigned n=b_line(cmd);
    if(n==GU_LINE_REJECTED(GU_LINE_BYTES)) return;
    if(n<GU_LINE_BYTES && cmd[0]==':') {
        unsigned pick=*lane;
        if(same(cmd,":a") || same(cmd,":b")) {
            pick=same(cmd,":b"); *lane=pick;
            serial_write(pick?"EIDOLON_BROKER_SELECTED B\n":"EIDOLON_BROKER_SELECTED A\n");
        } else if(same(cmd,":good") || same(cmd,":bad")) {
            if(receipts_ready()) (void)swap(same(cmd,":good")?2:3);
            else serial_write("EIDOLON_BROKER_STORAGE_UNAVAILABLE\n");
        } else if(same(cmd,":quit")) {
#ifdef EIDOLON_BROKER_CLIENT_LEASES
            for(unsigned i=0;i<2;i++) { b_stop(&clients[i]); b_stop(&slots[i]); }
#endif
            serial_write("EIDOLON_BROKER_DONE\n"); eidolon_park();
        } else if(same(cmd,":restart")) {
            client_start(pick); client_notice(pick);
        } else if(same(cmd,":new")) {
            if(!receipts_ready()) { serial_write("EIDOLON_BROKER_STORAGE_UNAVAILABLE\n"); return; }
            uint64_t prior=bf_namespace(pick),peer=bf_namespace(1-pick);
            unsigned rc=bf_new_namespace(fs,pick);
            if(!rc) rc=commit();
            int remount=!efs_generation(fs) || nvme_volume_needs_recovery(&disk);
            if(remount && !reopen()) {
                serial_write("EIDOLON_BROKER_NAMESPACE_UNKNOWN\n"); eidolon_park();
            }
            /* A durable outcome determines which identity can be used next.
               A failed remount must never hand out a duplicate namespace. */
            if(!bf_init(fs) || bf_namespace(1-pick)!=peer || bf_namespace(pick)<prior ||
               bf_namespace(pick)-prior>1 || (!rc && bf_namespace(pick)==prior)) {
                serial_write("EIDOLON_BROKER_NAMESPACE_UNKNOWN\n"); eidolon_park();
            }
            if(remount && swap(active_image)!=B_OK) {
                serial_write("EIDOLON_BROKER_NAMESPACE_UNKNOWN\n"); eidolon_park();
            }
            if(bf_namespace(pick)!=prior) { client_start(pick); client_notice(pick); }
            if(rc) serial_write("EIDOLON_BROKER_NAMESPACE_NOT_CONFIRMED\n");
        } else serial_write("unknown supervisor command\n");
        return;
    }
    if(halted[*lane]) { serial_write("client stopped; use :restart or select another client\n"); return; }
    b_task *task=&clients[*lane];
    if(n<GU_LINE_BYTES) copy(box(task)->text,cmd,n+1);
    task->frame.rax=n; new_input(*lane); waiting[*lane]=0;
}
#endif
_Noreturn void b_run(efs_device d,const uint8_t id[16]) {
    static efs storage;
    size_t n=((uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start+4095)/4096;
    /* The client uses a private immutable RX copy in the same arena as the
       service images, with no alias in the user window. */
    static _Alignas(4096) uint8_t client_rx[16384];
    if(!n || n>4 || !b_service_start(&storage,d,id)) eidolon_park();
    copy(client_rx,gu_blob_start,(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start);
#ifdef EIDOLON_BROKER_MULTI
    for(unsigned i=0;i<2;i++) { client_start(i); client_notice(i); }
    serial_write("EIDOLON_GUEST_READY x64 multi-client file broker\n");
#else
    b_start(&clients[0]);
    new_input(0);
#ifdef EIDOLON_BROKER_FILES
    serial_write("EIDOLON_GUEST_READY x64 scoped file broker\n");
#else
    serial_write("EIDOLON_GUEST_READY x64 broker fixture\n");
#endif
#endif
    notice("EIDOLON_BROKER_BASELINE",active_image,epoch);
    unsigned lane=0;
    for(;;) {
#ifdef EIDOLON_BROKER_MULTI
        if(waiting[lane]) { console(&lane); continue; }
#endif
        b_task *client=&clients[lane];
        b_message *m=box(client);
        const int out_of_traps=!client_traps[lane];
        int vec=0;
        if(!out_of_traps) {
            --client_traps[lane];
            vec=b_enter(client,client_rx,(unsigned)n,&client_ticks[lane]);
        }
        uint64_t op=client->frame.rax;
        int bad_call=vec==128 && !client_call_known(op);
#ifdef EIDOLON_BROKER_MULTI
        if(vec!=128 || bad_call || op==B_EXIT) {
            forget(lane);
#ifdef EIDOLON_BROKER_CLIENT_LEASES
            b_stop(client);
#else
            b_start(client);
#endif
            waiting[lane]=halted[lane]=1;
            if(bad_call) serial_write("EIDOLON_BROKER_CLIENT_REASON bad-call\n");
            else if(out_of_traps || vec==64)
                serial_write(out_of_traps?"EIDOLON_BROKER_CLIENT_REASON trap-budget\n":
                                         "EIDOLON_BROKER_CLIENT_REASON timer\n");
            serial_write(lane?"EIDOLON_BROKER_CLIENT_STOP B\n":"EIDOLON_BROKER_CLIENT_STOP A\n");
            continue;
        }
#else
        if(bad_call) { serial_write("EIDOLON_BROKER_CLIENT_STOP bad-call\n"); eidolon_park(); }
        if(vec!=128) { serial_write("EIDOLON_BROKER_CLIENT_STOP\n"); eidolon_park(); }
#endif
        switch(op) {
#ifdef EIDOLON_BROKER_MULTI
        case B_LINE: waiting[lane]=1; break;
#else
        case B_LINE: client->frame.rax=b_line(m->text); new_input(lane); break;
#endif
        case B_OUTPUT:
            for(unsigned i=0;i<GU_LINE_BYTES && m->text[i] && output_left[lane];i++,output_left[lane]--) {
                unsigned ch=(uint8_t)m->text[i];
                (void)serial_put_checked(ch=='\n'||(ch>=32 && ch<127)?(uint8_t)ch:(uint8_t)'?');
            }
            break;
        case B_REQUEST: b_service_request(lane,m); break;
        case B_EXIT: serial_write("EIDOLON_BROKER_DONE\n"); eidolon_park();
        default: break; /* classified before dispatch */
        }
    }
}

#endif /* standalone broker console */
