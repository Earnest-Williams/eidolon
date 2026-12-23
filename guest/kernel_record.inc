/* Replay R1: recording one launch (docs/native-replay.md, "Recording").

   A recording observes; it never changes what the program sees (rule 1).
   It hooks the one place every ring-3 thread resumes, worker_enter, on
   the boot processor and on application processors alike. A thread that
   leaves on a call (vector 128) or on an emulated counter read (vector 13,
   error 0) opens a record: its registers, a digest of its whole state, and
   for a call the mailbox as the program presented it. Its next resume
   closes the record however the call completed (dispatcher, fast path or
   a later completion) and appends one entry: what the kernel changed in
   the registers and the mailbox. No call has recording code of its own
   (rule 2), so a call number added later is recorded unchanged; a call
   the launch ends on (a refused number, an exit) is the end's open call.

   The log is a byte stream in frames of the pool's recording account,
   never the program's. Mailboxes are stored as changes: what the program
   presented against what the thread's previous entry left (zeros before
   its first), and what the kernel left against what was presented. Each
   changed run of bytes is a payload, stored once, keyed by digest. At
   replay.log_bytes the log is marked partial and the run carries on. A
   finished log is sealed with SHA-256 and kept in a small ring:
   "recordings" lists it and "recording ID" prints one log.

   Format 2 (all integers little-endian):
     header  'H' magic[8]="EIDREC02" revision(len8,bytes) image_sha256[32]
             mailbox_bytes32 argc32 { len16 bytes } time_ms64 memory64
             granted64 ncaps32 { kind64 handle64 } vendor[12] cpuid1_eax32
             hypervisor[12] cr0 cr4 xcr0 efer(64 each) cpuid_fault8 guard8
             ap_slot8 profile_len16 profile[profile_len] profile_id[32]
             guarantee8(1 exact, 2 conditional) mediation8(bits: 1 the
             debug-register guard, 2 CPUID faulting, 4 page stepping;
             informational: a replay chooses its own) guard_starts8
             (cpuid_fault8: offered; whether it was used is mediation bit 2)
             (profile: the canonical encoding in kernel_vcpu_profile.inc)
     payload 'P' digest[16] len32 bytes           (before its first use)
     entry   'E' call  mask32 { value64 per set bit of struct frame } changes
             where call = stamp64 thread8 kind8(1 call, 2 counter read)
             op64 rdi64 rsi64 rdx64 state_digest[32] mail_digest[16]
             presented-changes, and changes = n16 { off16 len16 digest[16] }
             (a counter read has no mailbox: both change lists are empty)
     partial 'X' stamp64 entries64               (entries stop here)
     invalid 'V' stamp64 entries64 reason(len8)  (R4.4; entries stop here:
             the run left what its mediation promises)
     end     'Z' reason(len8) detail(len8) status64 fault_address64
             open8 [open call]
             thread8 frame[176] fx[832] fs_base64 ds16 es16 fs16 gs16
             (open is 1 when the main thread ended inside a call; the call
             follows in the same form as an entry's)
   Digests are the first 16 bytes of SHA-256. A state digest is two: the
   frame (vector and error code zeroed, RF clear) with FS base and selectors, then
   the vector state in canonical form (rec_fx_canonical); a mail digest
   covers the whole presented mailbox. */
#ifdef EIDOLON_LAUNCH_RESIDENT
#include "kernel_revision.h"
#include "../src/hash.h"
static settings gk_settings;
#if EIDOLON_LAUNCH_TEST
#define REC_QUIET(on) (launch_payload_quiet=(on))
#else
#define REC_QUIET(on) ((void)0)
#endif
static int launch_decimal(const char *,unsigned,uint64_t *);
#ifdef EIDOLON_RESTORE_POINTS
static efs_rc sandbox_settings_read(const char *,settings *,size_t *);
#endif
/* R4.2: what a recording guarantees. Exact: nothing in the image reads the
   machine except through calls and mediated instructions. Conditional: the
   guard covers every start, but a program can suppress a breakpoint (RF),
   so its replay is exact unless it did. */
enum { REC_EXACT=1, REC_CONDITIONAL=2, REC_MEDIATION_GUARD=1, REC_MEDIATION_FAULT=2, REC_MEDIATION_STEP=4 };
enum { REC_SLOTS=8, REC_WORK=4, REC_FRAMES_MAX=4096, REC_SEEN=512,
       REC_END_RESERVE=4096, REC_DIGEST=16, REC_STATE=32, REC_FLAGS_RF=1u<<16, REC_THREADS=GU_EXTRA_THREADS+1, REC_RANGES=64 };
enum { REC_FREE, REC_ACTIVE, REC_SEALED };
enum { REC_KIND_CALL=1, REC_KIND_COUNTER=2 };
typedef struct { uint16_t off,len; uint8_t digest[REC_DIGEST]; } rec_range;
/* The mailboxes a log being written needs; sealed logs keep none. */
typedef struct {
    gu_mail presented[REC_THREADS], after[REC_THREADS], scratch;
    unsigned used;
} rec_work;
typedef struct {
    unsigned state, partial, frames, nseen, lock, work, guarantee;
    const char *invalid; /* R4.4: why the guarantee no longer holds, or null */
    uint64_t id, receipt, bytes, limit, entries;
    unsigned frame[REC_FRAMES_MAX];
    uint8_t *page;
    tw_sha sha;
    uint8_t digest[32];
    uint8_t seen[REC_SEEN][REC_DIGEST];
    gu_thread *main;
} rec_log;
static rec_log rec_logs[REC_SLOTS];
static rec_work rec_works[REC_WORK];
static uint64_t rec_serial, rec_stamp;

static rec_log *rec_of(const gu_sandbox *s) {
    return s->launch.record && s->launch.record<=REC_SLOTS?&rec_logs[s->launch.record-1]:0;
}
static void rec_lock(rec_log *r) {
    while(__atomic_exchange_n(&r->lock,1,__ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}
static void rec_unlock(rec_log *r) { __atomic_store_n(&r->lock,0,__ATOMIC_RELEASE); }
static void rec_digest(const void *p,size_t n,uint8_t out[REC_DIGEST]) {
    uint8_t full[32];
    tw_hash((const uint8_t *)p,(unsigned)n,full);
    bytes(out,full,REC_DIGEST);
}
/* Append bytes; take a frame of the recording account when the current
   one is full. 0 when no frame can be taken. */
static int rec_raw(rec_log *r,const void *data,size_t n) {
    const uint8_t *p=(const uint8_t *)data;
    while(n) {
        const unsigned at=(unsigned)(r->bytes%PAGE);
        if(!at) {
            fp_pool *pool=frame_seed_pool();
            fp_lease l;
            if(r->frames==REC_FRAMES_MAX || !pool || !fp_take(pool,FRAME_SEED_RECORD_PARENT,&l)) return 0;
            r->page=fp_map(pool,l);
            if(!r->page) eidolon_park();
            r->frame[r->frames++]=l.index;
        }
        const size_t k=PAGE-at<n?PAGE-at:n;
        bytes(r->page+at,p,k);
        tw_sha_update(&r->sha,p,k);
        r->bytes+=k; p+=k; n-=k;
    }
    return 1;
}
static void rec_u8(rec_log *r,uint64_t v) { const uint8_t b=(uint8_t)v; (void)rec_raw(r,&b,1); }
static void rec_u16(rec_log *r,uint64_t v) { const uint16_t b=(uint16_t)v; (void)rec_raw(r,&b,2); }
static void rec_u32(rec_log *r,uint64_t v) { const uint32_t b=(uint32_t)v; (void)rec_raw(r,&b,4); }
static void rec_u64(rec_log *r,uint64_t v) { (void)rec_raw(r,&v,8); }
static void rec_text(rec_log *r,const char *s) {
    size_t n=0; while(s && s[n] && n<255) ++n;
    rec_u8(r,n); (void)rec_raw(r,s,n);
}
static void rec_free(rec_log *r) {
    fp_pool *pool=frame_seed_pool();
    for(unsigned i=0;i<r->frames;i++) {
        fp_lease l;
        if(!pool || !fp_lease_at(pool,r->frame[i],FRAME_SEED_RECORD_PARENT,&l) ||
           !fp_unmapped(pool,l) || !fp_retire(pool,l) || !fp_scrub_lease(pool,l)) eidolon_park();
    }
    if(r->work) rec_works[r->work-1].used=0;
    clear(r,sizeof(*r));
}
/* A payload record unless the log already holds these bytes. */
static void rec_payload(rec_log *r,const void *p,size_t n,uint8_t digest[REC_DIGEST]) {
    rec_digest(p,n,digest);
    for(unsigned i=0;i<r->nseen;i++) {
        unsigned k=0;
        while(k<REC_DIGEST && r->seen[i][k]==digest[k]) ++k;
        if(k==REC_DIGEST) return;
    }
    if(r->nseen<REC_SEEN) bytes(r->seen[r->nseen++],digest,REC_DIGEST);
    rec_u8(r,'P'); (void)rec_raw(r,digest,REC_DIGEST); rec_u32(r,n); (void)rec_raw(r,p,n);
}
/* The runs where b differs from a, joined across fewer than 32 equal
   bytes; payloads for each run are written first. */
static unsigned rec_changes(rec_log *r,const uint8_t *a,const uint8_t *b,rec_range *out) {
    unsigned n=0;
    for(unsigned i=0;i<sizeof(gu_mail);) {
        if(a[i]==b[i]) { ++i; continue; }
        unsigned j=i+1, same=0;
        while(j<sizeof(gu_mail) && same<32) { same=a[j]==b[j]?same+1:0; ++j; }
        const unsigned end=j-same;
        if(n==REC_RANGES) out[REC_RANGES-1].len=(uint16_t)(end-out[REC_RANGES-1].off);
        else { out[n].off=(uint16_t)i; out[n].len=(uint16_t)(end-i); ++n; }
        i=end;
    }
    for(unsigned i=0;i<n;i++) rec_payload(r,b+out[i].off,out[i].len,out[i].digest);
    return n;
}
static void rec_ranges(rec_log *r,const rec_range *x,unsigned n) {
    rec_u16(r,n);
    for(unsigned i=0;i<n;i++) { rec_u16(r,x[i].off); rec_u16(r,x[i].len); (void)rec_raw(r,x[i].digest,REC_DIGEST); }
}
/* The vector state as the program sees it. FXSAVE never writes bytes
   416-511 or anything past 512, and XSAVE leaves a component whose in-use
   bit is clear unwritten, so those bytes are whatever an earlier save left
   there (a slice on another core, an earlier state). Equal states must
   hash equal: a clear component reads as its initial state, and the
   header (whose in-use bits xgetbv(1) would show, not yet virtualized)
   and the unwritten bytes are zero. */
static void rec_fx_canonical(uint8_t fx[GU_FX_BYTES]) {
    clear(fx+416,96);
    if(!gu_xsave_on) { clear(fx+512,GU_FX_BYTES-512); return; }
    uint64_t in_use;
    bytes(&in_use,fx+512,8);
    if(!(in_use&1)) {
        /* x87 initial state: FCW 0x037f, every other field and ST0-7 zero. */
        clear(fx,24); fx[0]=0x7f; fx[1]=0x03;
        clear(fx+32,128);
    }
    if(!(in_use&2)) clear(fx+160,256); /* XMM0-15 */
    if(!(in_use&4)) clear(fx+576,256); /* the upper halves of YMM0-15 */
    clear(fx+512,64);
}
/* Two digests, so a divergence can say which differs: the registers
   (with FS base and selectors), then the vector state. */
static void rec_state_digest(const gu_thread *t,uint8_t out[REC_STATE]) {
    struct {
        struct frame f;
        uint64_t fs_base;
        uint16_t sel[4];
    } st;
    uint8_t fx[GU_FX_BYTES];
    clear(&st,sizeof(st));
    bytes(&st.f,&t->regs,sizeof(st.f));
    st.f.vec=0; st.f.error=0;
    /* RF (the resume flag) is not the program's: an interrupt can leave it
       set in the frame of the call that follows, and no instruction the
       program runs can read it (pushf clears it). */
    st.f.flags&=~REC_FLAGS_RF;
    st.fs_base=t->fs_base;
    st.sel[0]=t->ds; st.sel[1]=t->es; st.sel[2]=t->fs; st.sel[3]=t->gs;
    rec_digest(&st,sizeof(st),out);
    bytes(fx,t->fx,GU_FX_BYTES);
    rec_fx_canonical(fx);
    rec_digest(fx,GU_FX_BYTES,out+REC_DIGEST);
}
static void rec_cpuid(unsigned leaf,unsigned out[4]) {
    __asm__ volatile("cpuid":"=a"(out[0]),"=b"(out[1]),"=c"(out[2]),"=d"(out[3]):"a"(leaf),"c"(0));
}

/* Called once the launch is set up and before its first resume. A log
   that cannot start leaves the launch unrecorded: never refused (rule 1). */
/* R4.4: whether the launch's image is stepped (runtime.c decides the same
   from the mapped pages; both read the same pinned bytes). */
static int launch_stepped(const gu_sandbox *s) {
    return (s->launch.guard.klass==GU_GUARD_OVERFLOW && s->launch.step_mode>=GU_STEP_OVERFLOW) ||
           (s->launch.guard.klass==GU_GUARD_GUARDED && s->launch.step_mode==GU_STEP_ALL);
}
static void record_begin(gu_sandbox *s,const char *path) {
    s->launch.record=0;
    unsigned work=REC_WORK;
    for(unsigned i=0;i<REC_WORK;i++) if(!rec_works[i].used) { work=i; break; }
    if(work==REC_WORK) { serial_write("EIDOLON_RECORDING_UNAVAILABLE reason=all-logs-active\n"); return; }
    unsigned slot=REC_SLOTS;
    for(unsigned i=0;i<REC_SLOTS;i++) if(rec_logs[i].state==REC_FREE) { slot=i; break; }
    if(slot==REC_SLOTS) {
        uint64_t oldest=UINT64_MAX;
        for(unsigned i=0;i<REC_SLOTS;i++)
            if(rec_logs[i].state==REC_SEALED && rec_logs[i].id<oldest) { oldest=rec_logs[i].id; slot=i; }
        if(slot==REC_SLOTS) { serial_write("EIDOLON_RECORDING_UNAVAILABLE reason=all-logs-active\n"); return; }
        rec_free(&rec_logs[slot]);
    }
    rec_log *r=&rec_logs[slot];
    clear(r,sizeof(*r));
    clear(&rec_works[work],sizeof(rec_works[work]));
    rec_works[work].used=1;
    r->work=work+1;
    r->state=REC_ACTIVE;
    r->id=++rec_serial;
    r->limit=setting_get(&gk_settings,SET_REPLAY_LOG_BYTES,SETTINGS_SYSTEM,0);
    tw_sha_begin(&r->sha);
    s->launch.record=slot+1;
    /* The image, hashed as admitted. */
    uint8_t image[32];
    {
        tw_sha h;
        uint8_t chunk[512];
        tw_sha_begin(&h);
        int readable=1;
        REC_QUIET(1);
        for(uint64_t at=0;at<s->launch.size && readable;) {
            const size_t n=s->launch.size-at<sizeof(chunk)?(size_t)(s->launch.size-at):sizeof(chunk);
            readable=s->launch.read(s->launch.ctx,at,chunk,n);
            if(readable) tw_sha_update(&h,chunk,n);
            at+=n;
        }
        REC_QUIET(0);
        if(!readable) {
            serial_write("EIDOLON_RECORDING_UNAVAILABLE reason=image-unreadable\n");
            rec_free(r);
            s->launch.record=0;
            return;
        }
        tw_sha_end(&h,image);
    }
    rec_u8(r,'H');
    (void)rec_raw(r,"EIDREC02",8);
    rec_text(r,EIDOLON_KERNEL_REVISION);
    (void)rec_raw(r,image,sizeof(image));
    rec_u32(r,sizeof(gu_mail));
    rec_u32(r,s->launch.argc);
    for(unsigned i=0;i<s->launch.argc;i++) {
        const char *a=i?s->launch.args[i]:path;
        size_t n=0; while(a[n]) ++n;
        rec_u16(r,n); (void)rec_raw(r,a,n);
    }
    rec_u64(r,s->launch.time_ms); rec_u64(r,s->launch.memory_bytes); rec_u64(r,s->launch.granted);
    rec_u32(r,s->launch.ncaps);
    for(unsigned i=0;i<s->launch.ncaps;i++) { rec_u64(r,s->launch.caps[i].kind); rec_u64(r,s->launch.caps[i].handle); }
    unsigned v[4], h[4]={0,0,0,0};
    rec_cpuid(0,v);
    (void)rec_raw(r,&v[1],4); (void)rec_raw(r,&v[3],4); (void)rec_raw(r,&v[2],4);
    rec_cpuid(1,v);
    const unsigned signature=v[0], hypervisor=(v[2]>>31)&1;
    rec_u32(r,signature);
    if(hypervisor) rec_cpuid(0x40000000,h);
    (void)rec_raw(r,&h[1],4); (void)rec_raw(r,&h[2],4); (void)rec_raw(r,&h[3],4);
    rec_u64(r,machine_target.cr0); rec_u64(r,machine_target.cr4);
    rec_u64(r,machine_target.xcr0); rec_u64(r,machine_target.efer);
    rec_u8(r,cpuid_faulting()); rec_u8(r,(uint8_t)s->launch.guard.klass);
#ifdef EIDOLON_AP_EXEC
    rec_u8(r,s->launch.ap_slot);
#else
    rec_u8(r,0);
#endif
    {
        /* Format 2 (R4.2): the profile the run is answered from, whole, and
           its id; what the recording guarantees; what mediates it. */
        const vcpu_profile *p=vcpu_of(s);
        uint8_t encoded[VCPU_BYTES_MAX];
        const unsigned n=vcpu_encode(p,encoded);
        rec_u16(r,n); (void)rec_raw(r,encoded,n); (void)rec_raw(r,p->digest,32);
        /* R4.4: the debug registers alone are conditional (a program can
           suppress a breakpoint); stepping and faulting are exact. */
        const int stepped=launch_stepped(s);
        const int guard=s->launch.guard.klass==GU_GUARD_GUARDED && !stepped;
        r->guarantee=guard?REC_CONDITIONAL:REC_EXACT;
        rec_u8(r,r->guarantee);
        rec_u8(r,(guard?REC_MEDIATION_GUARD:0)|(gu_rt_cpuid_faults?REC_MEDIATION_FAULT:0)|
                 (stepped?REC_MEDIATION_STEP:0));
        rec_u8(r,s->launch.guard.klass==GU_GUARD_CLEAN?0:s->launch.guard.count);
    }
    serial_write("EIDOLON_RECORDING_BEGIN id="); serial_dec(r->id,1);
    serial_write(" limit="); serial_dec(r->limit,1);
    serial_write(r->guarantee==REC_CONDITIONAL?" guarantee=conditional":" guarantee=exact");
    serial_write(" profile="); vcpu_id_write(vcpu_of(s)); serial_write("\n");
}
static void record_open(gu_sandbox *s,gu_thread *t) {
    t->rec_open=0;
    rec_log *r=rec_of(s);
    if(!r || r->state!=REC_ACTIVE) return;
    const unsigned kind=t->regs.vec==128?REC_KIND_CALL:
                        t->regs.vec==13 && !t->regs.error && !t->cpuid_stop?REC_KIND_COUNTER:0;
    if(!kind || t->mail_index>=REC_THREADS) return;
    rec_work *w=&rec_works[r->work-1];
    bytes(&t->rec_regs,&t->regs,sizeof(t->rec_regs));
    rec_state_digest(t,t->rec_state);
    if(kind==REC_KIND_CALL) {
        gu_rt_mail_copy(SPACE_ARGS(s) t->mail_index,&w->presented[t->mail_index],0);
        rec_digest(&w->presented[t->mail_index],sizeof(gu_mail),t->rec_mail);
    } else clear(t->rec_mail,sizeof(t->rec_mail));
    t->rec_stamp=__atomic_add_fetch(&rec_stamp,1,__ATOMIC_RELAXED);
    t->rec_open=kind;
    if(t->mail_index==0) r->main=t;
}
static void record_hex(const uint8_t *p,unsigned n) {
    for(unsigned i=0;i<n;i++) serial_hex_width(p[i],2);
}
/* The call half of an entry: who called what, and what it presented,
   as changes against what the thread's previous entry left. The change
   list (and its payloads) is computed before anything of the entry is
   written, so every payload precedes the entry that names it. */
static unsigned rec_presented(rec_log *r,const gu_thread *t,unsigned kind,rec_range *pre) {
    if(kind!=REC_KIND_CALL) return 0;
    rec_work *w=&rec_works[r->work-1];
    return rec_changes(r,(const uint8_t *)&w->after[t->mail_index],
                       (const uint8_t *)&w->presented[t->mail_index],pre);
}
static void rec_call(rec_log *r,const gu_thread *t,unsigned kind,const rec_range *pre,unsigned npre) {
    uint64_t op=t->rec_regs.rax;
    if(kind==REC_KIND_COUNTER) op=t->regs.rip-t->rec_regs.rip==3?0x0f01f9:0x0f31;
    rec_u64(r,t->rec_stamp); rec_u8(r,t->mail_index); rec_u8(r,kind);
    rec_u64(r,op); rec_u64(r,t->rec_regs.rdi); rec_u64(r,t->rec_regs.rsi); rec_u64(r,t->rec_regs.rdx);
    (void)rec_raw(r,t->rec_state,REC_STATE); (void)rec_raw(r,t->rec_mail,REC_DIGEST);
    rec_ranges(r,pre,npre);
}
static void record_close(gu_sandbox *s,gu_thread *t) {
    const unsigned kind=t->rec_open;
    t->rec_open=0;
    rec_log *r=rec_of(s);
    if(!kind || !r || r->state!=REC_ACTIVE) return;
    rec_work *w=&rec_works[r->work-1];
    const unsigned me=t->mail_index;
    rec_lock(r);
    if(r->partial || r->invalid) { rec_unlock(r); return; }
    /* Room for the worst entry (two whole mailboxes) and the end. */
    if(r->bytes+3*sizeof(gu_mail)+2*REC_RANGES*21+512+REC_END_RESERVE>r->limit) {
        r->partial=1;
        rec_u8(r,'X'); rec_u64(r,t->rec_stamp); rec_u64(r,r->entries);
        rec_unlock(r);
        return;
    }
    rec_range pre[REC_RANGES], out[REC_RANGES];
    const unsigned npre=rec_presented(r,t,kind,pre);
    unsigned nout=0;
    if(kind==REC_KIND_CALL) {
        gu_rt_mail_copy(SPACE_ARGS(s) me,&w->scratch,0);
        nout=rec_changes(r,(const uint8_t *)&w->presented[me],(const uint8_t *)&w->scratch,out);
        bytes(&w->after[me],&w->scratch,sizeof(gu_mail));
    }
    const uint64_t *was=(const uint64_t *)&t->rec_regs, *now=(const uint64_t *)&t->regs;
    const unsigned fields=sizeof(struct frame)/8;
    uint32_t mask=0;
    for(unsigned i=0;i<fields;i++) if(i!=15 && i!=16 && was[i]!=now[i]) mask|=UINT32_C(1)<<i;
    rec_u8(r,'E');
    rec_call(r,t,kind,pre,npre);
    rec_u32(r,mask);
    for(unsigned i=0;i<fields;i++) if(mask&(UINT32_C(1)<<i)) rec_u64(r,now[i]);
    rec_ranges(r,out,nout);
    ++r->entries;
    rec_unlock(r);
}
/* R4.4: the run left what its mediation can promise. The log says where
   (an 'V' mark, like a partial one) and why; entries stop there, so a
   replay reproduces the run up to the mark and claims nothing after it.
   The run carries on unchanged. */
__attribute__((unused)) static void record_invalidate(gu_sandbox *s,const char *why) {
    rec_log *r=rec_of(s);
    if(!r || r->state!=REC_ACTIVE) return;
    rec_lock(r);
    if(!r->invalid && !r->partial) {
        r->invalid=why;
        rec_u8(r,'V'); rec_u64(r,rec_stamp); rec_u64(r,r->entries); rec_text(r,why);
    }
    rec_unlock(r);
}
static void record_guarantee_write(const rec_log *r) {
    if(r->invalid) {
        serial_write(" guarantee=invalidated invalidated="); serial_write(r->invalid);
    } else serial_write(r->guarantee==REC_CONDITIONAL?" guarantee=conditional":" guarantee=exact");
}
/* The end: why the launch ended, the call it ended in if any, and the
   main thread's final state. Then seal, report and keep the log. */
static uint64_t record_end(gu_sandbox *s,const char *reason,uint64_t receipt) {
    rec_log *r=rec_of(s);
    s->launch.record=0;
    if(!r || r->state!=REC_ACTIVE) return 0;
    rec_lock(r);
    gu_thread *t=r->main;
    const unsigned open=t && t->rec_open;
    rec_range pre[REC_RANGES];
    const unsigned npre=open?rec_presented(r,t,t->rec_open,pre):0;
    rec_u8(r,'Z'); rec_text(r,reason); rec_text(r,s->launch.reason); rec_u64(r,s->launch.status);
    rec_u64(r,s->launch.fault_address);
    rec_u8(r,open);
    if(open) { rec_call(r,t,t->rec_open,pre,npre); t->rec_open=0; }
    struct frame f;
    uint8_t fx[GU_FX_BYTES];
    clear(&f,sizeof(f)); clear(fx,sizeof(fx));
    if(t) { bytes(&f,&t->regs,sizeof(f)); bytes(fx,t->fx,sizeof(fx)); }
    rec_u8(r,0); (void)rec_raw(r,&f,sizeof(f)); (void)rec_raw(r,fx,sizeof(fx));
    rec_u64(r,t?t->fs_base:0);
    rec_u16(r,t?t->ds:0); rec_u16(r,t?t->es:0); rec_u16(r,t?t->fs:0); rec_u16(r,t?t->gs:0);
    tw_sha_end(&r->sha,r->digest);
    r->state=REC_SEALED;
    r->receipt=receipt;
    rec_works[r->work-1].used=0;
    r->work=0;
    r->main=0;
    rec_unlock(r);
    serial_write("EIDOLON_RECORDING id="); serial_dec(r->id,1);
    serial_write(" receipt="); serial_dec(r->receipt,1);
    serial_write(" entries="); serial_dec(r->entries,1);
    serial_write(" bytes="); serial_dec(r->bytes,1);
    serial_write(" frames="); serial_dec(r->frames,1);
    serial_write(" partial="); serial_dec(r->partial,1);
    serial_write(" sha256="); record_hex(r->digest,32);
    record_guarantee_write(r);
    serial_write("\n");
    return r->id;
}
static void recordings_command(void) {
    unsigned any=0;
    for(uint64_t id=1;id<=rec_serial;id++)
        for(unsigned i=0;i<REC_SLOTS;i++) {
            const rec_log *r=&rec_logs[i];
            if(r->state!=REC_SEALED || r->id!=id) continue;
            any=1;
            serial_write("EIDOLON_RECORDING id="); serial_dec(r->id,1);
            serial_write(" receipt="); serial_dec(r->receipt,1);
            serial_write(" entries="); serial_dec(r->entries,1);
            serial_write(" bytes="); serial_dec(r->bytes,1);
            serial_write(" frames="); serial_dec(r->frames,1);
            serial_write(" partial="); serial_dec(r->partial,1);
            serial_write(" sha256="); record_hex(r->digest,32);
            record_guarantee_write(r);
            serial_write("\n");
        }
    if(!any) serial_write("EIDOLON_RECORDINGS none\n");
}
static int replay_uses(const rec_log *);
/* "recording ID": the sealed log as hexadecimal lines of 96 bytes.
   "recording drop ID": discard it and give its frames back. */
static void recording_command(const char *arg) {
    uint64_t id=0;
    unsigned n=0;
    const int drop=arg[0]=='d' && arg[1]=='r' && arg[2]=='o' && arg[3]=='p' && arg[4]==' ';
    if(drop) arg+=5;
    while(arg[n]) ++n;
    if(!launch_decimal(arg,n,&id)) { serial_write("usage: recording [drop] ID\n"); return; }
    rec_log *r=0;
    for(unsigned i=0;i<REC_SLOTS;i++)
        if(rec_logs[i].state==REC_SEALED && rec_logs[i].id==id) r=&rec_logs[i];
    if(!r) { serial_write("EIDOLON_RECORDING_REFUSED reason=no-such-recording\n"); return; }
    if(drop) {
        if(replay_uses(r)) { serial_write("EIDOLON_RECORDING_REFUSED reason=replaying\n"); return; }
        const unsigned frames=r->frames;
        rec_free(r);
        serial_write("EIDOLON_RECORDING_DROPPED id="); serial_dec(id,1);
        serial_write(" frames="); serial_dec(frames,1);
        serial_write("\n");
        return;
    }
    fp_pool *pool=frame_seed_pool();
    for(uint64_t at=0;at<r->bytes;) {
        const unsigned k=r->bytes-at<96?(unsigned)(r->bytes-at):96;
        serial_write("EIDOLON_RECORDING_DATA ");
        for(unsigned i=0;i<k;i++) {
            const uint64_t o=at+i;
            serial_hex_width(fp_physical(pool,r->frame[o/PAGE])[o%PAGE],2);
        }
        serial_write("\n");
        at+=k;
    }
    serial_write("EIDOLON_RECORDING_DATA_END id="); serial_dec(r->id,1);
    serial_write(" bytes="); serial_dec(r->bytes,1);
    serial_write(" sha256="); record_hex(r->digest,32);
    serial_write("\n");
}
#define RECORD_OPEN(s,t) record_open((s),(t))
#define RECORD_CLOSE(s,t) record_close((s),(t))
#else
#define RECORD_OPEN(s,t) ((void)0)
#define RECORD_CLOSE(s,t) ((void)0)
#endif
