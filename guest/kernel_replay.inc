/* Replay R2: run a recording again (docs/native-replay.md, "Replay").

   "replay ID" starts the recorded image with the recorded arguments,
   grants and capability handles, and from then on the log is the only
   authority for results and ends (rule 4). The real trap path runs and
   every call reaches worker_step as usual; there the replayer takes the
   next entry and checks the operation, its arguments, the digest of the
   thread's state and the digest of the mailbox it presented. Then, by the
   call's class (rule 3: handlers are substituted, nothing else):

     served     every call not listed below, unknown numbers included:
                the handler does not run; the logged register and mailbox
                changes are applied to the resident snapshot, and the real
                copy-out delivers them on resume.
     forced     GU_VM_MAP, GU_VM_MAP_REQUIRED, GU_VM_UNMAP, GU_THREAD_START,
                GU_THREAD_EXIT: refused in the log, refused without trying;
                done in the log, done for real and given the logged result.
                Done in the log but impossible here is the replay
                environment's failure, not a divergence.
     checked    GU_VM_QUERY, GU_EXIT: run for real; the result is compared.

   Counter reads are served from their entries. The first mismatch stops
   the replay ("replay-diverged") and names the entry. A call the original
   ended inside (the end record's open call) ends the replay the same way.
   At the end the reason, detail, status and the main thread's final
   registers and vector state are compared with the end record.

   "replay --image /work/PATH ID" is the comparison mode: another image
   against the same log. Thread-state and mailbox digests are not
   compared, memory calls run for real and are skipped in the log, inputs
   are served in order, and output bytes and the end are compared.

   The request and output budgets that input renews (F7) are renewed at
   every replayed call, so a run longer than one request window replays
   to its end. Replay opens no granted file or directory, writes nothing,
   prompts nobody and publishes nothing: every call that would is served.
   One replay runs at a time, on the boot processor. */
#ifdef EIDOLON_LAUNCH_RESIDENT
enum { RP_PAYLOADS=REC_SEEN+128, RP_PERFORM=-1 };
typedef struct { uint8_t digest[REC_DIGEST]; uint64_t at; uint32_t len; } rp_payload;
typedef struct {
    uint64_t stamp, op, args[3], values[22];
    unsigned thread, kind, npre, nout;
    uint32_t mask;
    uint8_t state[REC_STATE], mail[REC_DIGEST];
    rec_range pre[REC_RANGES], out[REC_RANGES];
} rp_entry;
typedef struct {
    unsigned active, compare, diverged, ended, environment, partial, invalidated, have_end, end_open, outside, guarantee;
    vcpu_profile profile; /* R4.2: the recorded profile */
    unsigned pending; /* a forced or checked call performed for real, awaiting resume */
    uint64_t pending_rax;
    const rec_log *log;
    gu_sandbox *sandbox;
    const gu_thread *main;
    uint64_t at, entries, end_status, end_address;
    rp_payload payloads[RP_PAYLOADS];
    unsigned npayloads, recent;
    rp_entry next, end_call;
    char end_reason[64], end_detail[64];
    struct frame end_frame;
    uint8_t end_fx[GU_FX_BYTES];
    gu_mail original[REC_THREADS], scratch, presented;
    unsigned have_original[REC_THREADS];
    /* What the replayed launch is given, from the header. */
    char path[GU_ARG_BYTES_MAX+8], argbuf[GU_ARG_TOTAL_MAX+GU_ARG_COUNT_MAX];
    const char *argv[GU_ARG_COUNT_MAX];
    unsigned argc, ncaps;
    uint64_t time_ms, memory, granted;
    gu_cap caps[GU_LAUNCH_CAPS_MAX];
    uint8_t image[32];
    uint64_t memory_override;
} rp_state;
static rp_state rp;

static int rp_read(uint64_t at,void *out,size_t n) {
    if(at+n>rp.log->bytes) return 0;
    fp_pool *pool=frame_seed_pool();
    uint8_t *p=(uint8_t *)out;
    for(size_t i=0;i<n;i++,at++) p[i]=fp_physical(pool,rp.log->frame[at/PAGE])[at%PAGE];
    return 1;
}
static uint64_t rp_u(unsigned size,int *ok) {
    uint64_t v=0;
    if(*ok && rp_read(rp.at,&v,size)) rp.at+=size; else *ok=0;
    return v;
}
static void rp_take(void *out,size_t n,int *ok) {
    if(*ok && rp_read(rp.at,out,n)) rp.at+=n; else *ok=0;
}
static void rp_text(char *out,size_t cap,int *ok) {
    const unsigned n=(unsigned)rp_u(1,ok);
    char tmp[256];
    rp_take(tmp,n,ok);
    const unsigned k=n<cap-1?n:(unsigned)cap-1;
    for(unsigned i=0;i<k;i++) out[i]=tmp[i];
    out[*ok?k:0]=0;
}
static void rp_changes(rec_range *x,unsigned *n,int *ok) {
    *n=(unsigned)rp_u(2,ok);
    if(*n>REC_RANGES) { *ok=0; *n=0; return; }
    for(unsigned i=0;i<*n;i++) {
        x[i].off=(uint16_t)rp_u(2,ok); x[i].len=(uint16_t)rp_u(2,ok); rp_take(x[i].digest,REC_DIGEST,ok);
    }
}
static void rp_call(rp_entry *e,int *ok) {
    e->stamp=rp_u(8,ok); e->thread=(unsigned)rp_u(1,ok); e->kind=(unsigned)rp_u(1,ok);
    e->op=rp_u(8,ok);
    for(unsigned i=0;i<3;i++) e->args[i]=rp_u(8,ok);
    rp_take(e->state,REC_STATE,ok); rp_take(e->mail,REC_DIGEST,ok);
    rp_changes(e->pre,&e->npre,ok);
    e->mask=0; e->nout=0;
}
/* Payloads are kept by digest: the first REC_SEEN (the recorder stores
   each of those once) and a window of the most recent ones (after that
   the recorder writes a payload again before each use). */
static void rp_index(const uint8_t *digest,uint64_t at,uint32_t len) {
    unsigned slot;
    if(rp.npayloads<RP_PAYLOADS) slot=rp.npayloads++;
    else { slot=REC_SEEN+rp.recent; rp.recent=(rp.recent+1)%(RP_PAYLOADS-REC_SEEN); }
    bytes(rp.payloads[slot].digest,digest,REC_DIGEST);
    rp.payloads[slot].at=at; rp.payloads[slot].len=len;
}
static const rp_payload *rp_find(const uint8_t *digest) {
    for(unsigned i=rp.npayloads;i--;) {
        unsigned k=0;
        while(k<REC_DIGEST && rp.payloads[i].digest[k]==digest[k]) ++k;
        if(k==REC_DIGEST) return &rp.payloads[i];
    }
    return 0;
}
/* Move to the next entry, indexing payloads on the way. 1: rp.next holds
   an entry; 0: the log has ended (end record read) or is partial or bad. */
static int rp_advance(void) {
    /* Nothing after a partial mark is read: the log ends there. */
    if(rp.partial) return 0;
    int ok=1;
    while(ok && rp.at<rp.log->bytes) {
        uint8_t tag=0;
        rp_take(&tag,1,&ok);
        if(tag=='P') {
            uint8_t digest[REC_DIGEST];
            rp_take(digest,REC_DIGEST,&ok);
            const uint32_t len=(uint32_t)rp_u(4,&ok);
            if(ok) rp_index(digest,rp.at,len);
            rp.at+=len;
        } else if(tag=='E') {
            rp_call(&rp.next,&ok);
            rp.next.mask=(uint32_t)rp_u(4,&ok);
            for(unsigned i=0;i<22;i++) if(rp.next.mask&(UINT32_C(1)<<i)) rp.next.values[i]=rp_u(8,&ok);
            rp_changes(rp.next.out,&rp.next.nout,&ok);
            if(ok) return 1;
        } else if(tag=='X') {
            (void)rp_u(8,&ok); (void)rp_u(8,&ok);
            rp.partial=1;
            return 0;
        } else if(tag=='V') {
            /* R4.4: the original left what its mediation promises here;
               the replay goes no further than a partial log's would. */
            char why[32];
            (void)rp_u(8,&ok); (void)rp_u(8,&ok);
            rp_text(why,sizeof(why),&ok);
            rp.partial=rp.invalidated=1;
            return 0;
        } else if(tag=='Z') {
            rp_text(rp.end_reason,sizeof(rp.end_reason),&ok);
            rp_text(rp.end_detail,sizeof(rp.end_detail),&ok);
            rp.end_status=rp_u(8,&ok);
            rp.end_address=rp_u(8,&ok);
            rp.end_open=(unsigned)rp_u(1,&ok);
            if(rp.end_open) rp_call(&rp.end_call,&ok);
            (void)rp_u(1,&ok);
            rp_take(&rp.end_frame,sizeof(rp.end_frame),&ok);
            rp_take(rp.end_fx,GU_FX_BYTES,&ok);
            rp.have_end=ok;
            return 0;
        } else ok=0;
    }
    return 0;
}
static const char *rp_op_name(uint64_t op) {
    switch(op) {
    case GU_SERVICE: return "service"; case GU_LINE: return "line"; case GU_OUTPUT: return "output";
    case GU_EXIT: return "exit"; case GU_BUDGET: return "budget"; case GU_CLOCK: return "clock";
    case GU_RANDOM: return "random"; case GU_KEY: return "key"; case GU_CAP_READ: return "cap-read";
    case GU_PUBLISH: return "publish"; case GU_SPAWN: return "spawn"; case GU_CHILD_WAIT: return "child-wait";
    case GU_CHILD_END: return "child-end"; case GU_CHILD_CLOSE: return "child-close";
    case GU_VM_MAP_REQUIRED: return "map-required"; case GU_THREAD_START: return "thread-start";
    case GU_THREAD_EXIT: return "thread-exit"; case GU_DIR_ENTRY: return "dir-entry";
    case GU_DIR_OPEN: return "dir-open"; case GU_CAP_CLOSE: return "cap-close"; case GU_CAP_WRITE: return "cap-write";
    case GU_VM_QUERY: return "vm-query"; case GU_VM_MAP: return "vm-map"; case GU_VM_UNMAP: return "vm-unmap";
    case 0x0f31: return "rdtsc"; case 0x0f01f9: return "rdtscp";
    default: return 0;
    }
}
static void rp_name(uint64_t op) {
    const char *n=rp_op_name(op);
    if(n) serial_write(n); else { serial_write("call-"); serial_dec(op,1); }
}
static int rp_memory(uint64_t op) { return op==GU_VM_MAP || op==GU_VM_MAP_REQUIRED || op==GU_VM_UNMAP || op==GU_VM_QUERY; }
static int rp_forced(uint64_t op) {
    return op==GU_VM_MAP || op==GU_VM_MAP_REQUIRED || op==GU_VM_UNMAP || op==GU_THREAD_START || op==GU_THREAD_EXIT;
}
static void rp_copy(char *to,size_t cap,const char *from) {
    size_t i=0;
    while(from && from[i] && i+1<cap) { to[i]=from[i]; ++i; }
    to[i]=0;
}
/* Stop: the first mismatch, reported with the entry and both sides. */
static int rp_diverge(gu_sandbox *s,const char *what,uint64_t want,uint64_t got) {
    rp.diverged=1;
    serial_write("EIDOLON_REPLAY_DIVERGED entry="); serial_dec(rp.entries+1,1);
    serial_write(" stamp="); serial_dec(rp.next.stamp,1);
    serial_write(" what="); serial_write(what);
    serial_write(" expected="); rp_name(want);
    serial_write(" got="); rp_name(got);
    serial_write("\n");
    fault(s,"replay-diverged");
    return 0;
}
static int rp_diverge_value(gu_sandbox *s,const char *what) {
    rp.diverged=1;
    serial_write("EIDOLON_REPLAY_DIVERGED entry="); serial_dec(rp.entries+1,1);
    serial_write(" stamp="); serial_dec(rp.next.stamp,1);
    serial_write(" what="); serial_write(what);
    serial_write(" call="); rp_name(rp.next.op);
    serial_write("\n");
    fault(s,"replay-diverged");
    return 0;
}
static const char *rp_state_differs(const uint8_t *got,const uint8_t *want) {
    for(unsigned k=0;k<REC_DIGEST;k++) if(got[k]!=want[k]) return "registers";
    for(unsigned k=REC_DIGEST;k<REC_STATE;k++) if(got[k]!=want[k]) return "vector-state";
    return 0;
}
/* A state divergence, with the replay's own registers: the log holds only
   the original's digests. */
static int rp_diverge_state(gu_sandbox *s,const gu_thread *t,const char *what) {
    serial_write("EIDOLON_REPLAY_STATE");
    const uint64_t *f=(const uint64_t *)&t->regs;
    for(unsigned i=0;i<sizeof(struct frame)/8;i++) { serial_write(" "); serial_hex_width(f[i],16); }
    serial_write(" fs_base="); serial_hex_width(t->fs_base,16);
    serial_write("\n");
    return rp_diverge_value(s,what);
}
static int rp_apply(const rec_range *x,unsigned n,gu_mail *m) {
    uint8_t *p=(uint8_t *)m;
    for(unsigned i=0;i<n;i++) {
        const rp_payload *pl=rp_find(x[i].digest);
        if(!pl || pl->len!=x[i].len || (unsigned)x[i].off+x[i].len>sizeof(gu_mail) ||
           !rp_read(pl->at,p+x[i].off,x[i].len)) return 0;
    }
    return 1;
}
/* The original's presented mailbox and the mailbox it left, rebuilt from
   the log for this thread; checks the presented digest. */
static int rp_original(const rp_entry *e,gu_mail *presented) {
    const unsigned t=e->thread;
    if(!rp.have_original[t]) clear(&rp.original[t],sizeof(gu_mail));
    bytes(presented,&rp.original[t],sizeof(gu_mail));
    if(!rp_apply(e->pre,e->npre,presented)) return 0;
    uint8_t d[REC_DIGEST];
    rec_digest(presented,sizeof(gu_mail),d);
    for(unsigned k=0;k<REC_DIGEST;k++) if(d[k]!=e->mail[k]) return 0;
    return 1;
}
/* The reason a replay ended as the log says; outlives the replay state,
   because the launch's own end report reads it afterwards. */
static char rp_end_why[64];
/* The original ended inside a handler or from outside: end the same way,
   in the state the end record holds (the handler may have changed it). */
static void rp_end_inside(gu_sandbox *s,gu_thread *t) {
    rp_copy(rp_end_why,sizeof(rp_end_why),rp.end_detail[0]?rp.end_detail:rp.end_reason);
    rp.ended=1;
    if(t) { bytes(&t->regs,&rp.end_frame,sizeof(t->regs)); bytes(t->fx,rp.end_fx,GU_FX_BYTES); }
    fault(s,rp_end_why);
}
/* The end record's open call: the original ended inside this call. */
static int rp_open_call(gu_sandbox *s,gu_thread *t,uint64_t op,unsigned kind) {
    if(!rp.have_end || !rp.end_open) {
        if(rp.have_end && !rp.compare) return rp_diverge(s,"call-after-end",0,op);
        if(rp.have_end) {
            /* An outside end (timeout, console end) lands between calls;
               until R9 makes it exact, the replay stops at the next one. */
            rp_end_inside(s,t);
            return 0;
        }
        rp.environment=1;
        serial_write("EIDOLON_REPLAY_ENVIRONMENT reason=");
        serial_write(rp.invalidated?"log-invalidated":rp.partial?"log-partial":"log-unreadable");
        serial_write("\n");
        fault(s,"replay-log-ends");
        return 0;
    }
    bytes(&rp.next,&rp.end_call,sizeof(rp.next));
    if(rp.end_call.kind!=kind || rp.end_call.op!=op) return rp_diverge(s,"operation",rp.end_call.op,op);
    if(!rp.compare) {
        uint8_t st[REC_STATE];
        rec_state_digest(t,st);
        const char *what=rp_state_differs(st,rp.end_call.state);
        if(what) return rp_diverge_state(s,t,what);
    }
    rp.end_open=0;
    rp.next.kind=0;
    if(op==GU_EXIT) return RP_PERFORM; /* checked: the real exit, compared at the end */
    rp_end_inside(s,t);
    return 0;
}
static int rp_check_call(gu_sandbox *s,gu_thread *t,unsigned kind) {
    const struct frame *regs=&t->regs;
    const uint64_t op=kind==REC_KIND_CALL?regs->rax:0;
    if(rp.next.thread!=t->mail_index) return rp_diverge_value(s,"thread");
    if(rp.next.kind!=kind) return rp_diverge(s,"kind",rp.next.op,kind==REC_KIND_CALL?op:0x0f31);
    if(kind==REC_KIND_CALL && rp.next.op!=op) return rp_diverge(s,"operation",rp.next.op,op);
    if(rp.compare) {
        if(kind==REC_KIND_CALL && !rp_memory(op) &&
           (rp.next.args[0]!=regs->rdi || rp.next.args[1]!=regs->rsi || rp.next.args[2]!=regs->rdx) &&
           op!=GU_OUTPUT) return rp_diverge_value(s,"arguments");
        return 1;
    }
    if(kind==REC_KIND_CALL &&
       (rp.next.args[0]!=regs->rdi || rp.next.args[1]!=regs->rsi || rp.next.args[2]!=regs->rdx))
        return rp_diverge_value(s,"arguments");
    uint8_t st[REC_STATE];
    rec_state_digest(t,st);
    const char *what=rp_state_differs(st,rp.next.state);
    if(what) return rp_diverge_state(s,t,what);
    return 1;
}
static void rp_registers(gu_thread *t) {
    uint64_t *now=(uint64_t *)&t->regs;
    for(unsigned i=0;i<22;i++) if(rp.next.mask&(UINT32_C(1)<<i)) now[i]=rp.next.values[i];
}
/* After an entry is used: the original's mailbox as it left it. */
static int rp_consume(gu_mail *presented) {
    const unsigned th=rp.next.thread;
    if(rp.next.kind==REC_KIND_CALL) {
        if(!rp_apply(rp.next.out,rp.next.nout,presented)) return 0;
        bytes(&rp.original[th],presented,sizeof(gu_mail));
        rp.have_original[th]=1;
    }
    ++rp.entries;
    return 1;
}
static void rp_renew(gu_sandbox *s) {
    /* A managed launch's cpu_ticks is its whole time budget, not a
       per-input slice (worker_begin): renewing it would cut it short. */
#ifdef EIDOLON_AP_EXEC
    if(!s->launch.managed)
#endif
        s->cpu_ticks=WORKER_TICKS;
    s->call_count=0; s->output_budget=GU_CONSOLE_BYTES;
}
/* A call trapped in a replayed launch. RP_PERFORM: let the dispatcher run
   it (forced or checked); otherwise the dispatcher's return value. */
static int replay_call(gu_sandbox *s,gu_thread *t) {
    rp_renew(s);
    if(!t->mail_index) rp.main=t;
    if(rp.diverged || rp.ended) return 0;
    const uint64_t op=t->regs.rax;
    for(;;) {
        if(!rp.next.kind && !rp_advance()) return rp_open_call(s,t,op,REC_KIND_CALL);
        /* Comparison mode: the original's memory calls are not the new
           image's; skip them in the log and run the new image's for real. */
        if(rp.compare && rp.next.kind==REC_KIND_CALL && rp_memory(rp.next.op)) {
            if(!rp_original(&rp.next,&rp.presented) || !rp_consume(&rp.presented)) return rp_diverge_value(s,"log");
            rp.next.kind=0;
            continue;
        }
        break;
    }
    if(rp.compare && rp_memory(op)) return RP_PERFORM;
    if(rp_check_call(s,t,REC_KIND_CALL)!=1) return 0;
    gu_mail *original=&rp.presented;
    if(!rp_original(&rp.next,original)) return rp_diverge_value(s,"log");
    /* The mailbox as presented now: exact mode compares its digest. */
    gu_rt_mail_copy(SPACE_ARGS(s) t->mail_index,&rp.scratch,0);
    if(!rp.compare) {
        uint8_t d[REC_DIGEST];
        rec_digest(&rp.scratch,sizeof(gu_mail),d);
        for(unsigned k=0;k<REC_DIGEST;k++) if(d[k]!=rp.next.mail[k]) return rp_diverge_value(s,"mailbox");
    } else if(op==GU_OUTPUT) {
        /* The bytes offered: n, then n bytes after the 88-byte header. */
        const uint32_t n=original->q.n<EI_DATA?original->q.n:EI_DATA;
        int same=rp.scratch.q.n==original->q.n;
        for(uint32_t i=0;same && i<n;i++) same=rp.scratch.q.bytes[i]==original->q.bytes[i];
        if(!same) return rp_diverge_value(s,"output");
    }
#if EIDOLON_LAUNCH_TEST
    if(op==GU_TEST_LEAK) {
        /* Left open on purpose: performed again, its answer neither served
           nor checked. The gate must catch what follows. */
        (void)rp_consume(original);
        rp.next.kind=0;
        return RP_PERFORM;
    }
#endif
    if(rp_forced(op) || op==GU_VM_QUERY) {
        const uint64_t want=rp.next.mask&1?rp.next.values[0]:op;
        if(rp_forced(op) && !want) {
            /* Refused in the log: refused here, without trying. */
            t->regs.rax=0;
            (void)rp_consume(original);
            rp.next.kind=0;
            return WORKER_RESUME;
        }
        rp.pending=1;
        rp.pending_rax=want;
        (void)rp_consume(original);
        rp.next.kind=0;
        return RP_PERFORM;
    }
    /* Served: the logged changes, delivered by the real copy-out. */
    bytes(t->mail_snapshot,&rp.scratch,sizeof(gu_mail));
    if(!rp_apply(rp.next.out,rp.next.nout,t->mail_snapshot)) return rp_diverge_value(s,"log");
    t->mail_pending=1;
    rp_registers(t);
    if(!rp_consume(original)) return rp_diverge_value(s,"log");
    rp.next.kind=0;
    return WORKER_RESUME;
}
/* An emulated counter read: served from its entry. 1 resumes, 0 ended. */
static int replay_counter(gu_sandbox *s,gu_thread *t) {
    if(!t->mail_index) rp.main=t;
    if(rp.diverged || rp.ended) return 0;
    if(!rp.next.kind && !rp_advance()) {
        if(rp.have_end && !rp.end_open && rp.compare) { rp_end_inside(s,t); return 0; }
        return rp_diverge(s,"counter-after-end",0,0x0f31);
    }
    if(rp_check_call(s,t,REC_KIND_COUNTER)!=1) return 0;
    rp_registers(t);
    ++rp.entries;
    rp.next.kind=0;
    return 1;
}
/* An end from outside the program after its last call, not one it
   caused: the deadline, the console, the machine (storage, memory, a
   core). */
static int rp_outside(void) {
    if(!rp.have_end || rp.end_open) return 0;
    static const char *const outside[]={"timeout","ended-by-console","storage-error","out-of-memory","core-offline"};
    for(unsigned i=0;i<sizeof(outside)/sizeof(outside[0]);i++) if(equals(rp.end_reason,outside[i])) return 1;
    return 0;
}
/* The log is used up and the original was stopped from outside: stop
   here, at its last logged call. Until R9 places such an end exactly,
   what is checked is every call up to it; the report says end=outside.
   1 if it ended the replay. */
static int rp_stop_outside(gu_sandbox *s,gu_thread *t) {
    if(rp.diverged || rp.ended || rp.environment || rp.next.kind) return 0;
    if(rp_advance() || !rp_outside()) return 0;
    rp.outside=1;
    rp_end_inside(s,t && !t->mail_index?t:0);
    return 1;
}
/* Before every resume: the result of a call performed for real, and an
   outside end once the log is used up. 0 ends the launch. */
static int replay_resume(gu_sandbox *s,gu_thread *t) {
    if(!rp.active || rp.sandbox!=s) return 1;
    if(rp.pending) {
        rp.pending=0;
        if(t->regs.rax!=rp.pending_rax) {
            if(!t->regs.rax) {
                /* Done in the log, impossible here: the environment's failure. */
                rp.environment=1;
                serial_write("EIDOLON_REPLAY_ENVIRONMENT reason=performed-call-refused entry=");
                serial_dec(rp.entries,1); serial_write("\n");
                fault(s,"replay-environment");
                return 0;
            }
            t->regs.rax=rp.pending_rax;
        }
    }
    return !rp_stop_outside(s,t);
}
static int replay_active(const gu_sandbox *s) { return rp.active && rp.sandbox==s; }
static int replay_uses(const rec_log *r) { return rp.active && rp.log==r; }

/* "replay [--image /work/PATH] [--memory BYTES] ID": check the log and
   what it names, then start it through the ordinary launch path. */
static void run_command(const char *,int);
static void launch_refused(const char *);
static int launch_is(const char *,unsigned,const char *);
static void replay_command(const char *cmd) {
    const char *p=cmd, *image=0;
    unsigned image_n=0;
    uint64_t id=0, memory=0;
    int have_id=0;
    while(*p) {
        while(*p==' ') ++p;
        const char *w=p;
        while(*p && *p!=' ') ++p;
        const unsigned n=(unsigned)(p-w);
        if(!n) break;
        if(n==7 && launch_is(w,n,"--image")) {
            while(*p==' ') ++p;
            image=p; while(*p && *p!=' ') ++p;
            image_n=(unsigned)(p-image);
        } else if(n==8 && launch_is(w,n,"--memory")) {
            while(*p==' ') ++p;
            const char *v=p; while(*p && *p!=' ') ++p;
            if(!launch_decimal(v,(unsigned)(p-v),&memory) || !memory || memory>GU_LAUNCH_MEMORY_MAX) {
                launch_refused("invalid-option"); return;
            }
        } else if(!have_id && launch_decimal(w,n,&id)) have_id=1;
        else { serial_write("usage: replay [--image /work/PATH] [--memory BYTES] ID\n"); return; }
    }
    if(!have_id) { serial_write("usage: replay [--image /work/PATH] [--memory BYTES] ID\n"); return; }
    if(rp.active) { launch_refused("replay-busy"); return; }
    const rec_log *log=0;
    for(unsigned i=0;i<REC_SLOTS;i++)
        if(rec_logs[i].state==REC_SEALED && rec_logs[i].id==id) log=&rec_logs[i];
    if(!log) { launch_refused("no-such-recording"); return; }
    clear(&rp,sizeof(rp));
    rp.log=log;
    rp.compare=image!=0;
    rp.memory_override=memory;
    /* The header (format 2); anything else is refused (rule 7). */
    int ok=1;
    uint8_t tag=0, magic[8];
    char revision[64];
    rp_take(&tag,1,&ok); rp_take(magic,8,&ok);
    if(!ok || tag!='H' || magic[0]!='E' || magic[1]!='I' || magic[2]!='D' || magic[3]!='R' ||
       magic[4]!='E' || magic[5]!='C' || magic[6]!='0' || magic[7]!='2') { clear(&rp,sizeof(rp)); launch_refused("log-format"); return; }
    rp_text(revision,sizeof(revision),&ok);
    if(!ok || !equals(revision,EIDOLON_KERNEL_REVISION)) { clear(&rp,sizeof(rp)); launch_refused("kernel-revision-differs"); return; }
    rp_take(rp.image,32,&ok);
    if(rp_u(4,&ok)!=sizeof(gu_mail)) ok=0;
    rp.argc=(unsigned)rp_u(4,&ok);
    if(!rp.argc || rp.argc>GU_ARG_COUNT_MAX) ok=0;
    unsigned used=0;
    for(unsigned i=0;ok && i<rp.argc;i++) {
        const unsigned n=(unsigned)rp_u(2,&ok);
        if(n>GU_ARG_BYTES_MAX || used+n+1>sizeof(rp.argbuf)) { ok=0; break; }
        rp_take(rp.argbuf+used,n,&ok);
        rp.argbuf[used+n]=0;
        rp.argv[i]=rp.argbuf+used;
        used+=n+1;
    }
    rp.time_ms=rp_u(8,&ok); rp.memory=rp_u(8,&ok); rp.granted=rp_u(8,&ok);
    rp.ncaps=(unsigned)rp_u(4,&ok);
    if(rp.ncaps>GU_LAUNCH_CAPS_MAX) ok=0;
    for(unsigned i=0;ok && i<rp.ncaps;i++) { rp.caps[i].kind=rp_u(8,&ok); rp.caps[i].handle=rp_u(8,&ok); }
    /* The CPU profile: exact replay needs the same one. */
    uint8_t vendor[12], hyper[12];
    rp_take(vendor,12,&ok);
    const uint32_t signature=(uint32_t)rp_u(4,&ok);
    rp_take(hyper,12,&ok);
    const uint64_t cr0=rp_u(8,&ok), cr4=rp_u(8,&ok), xcr0=rp_u(8,&ok), efer=rp_u(8,&ok);
    (void)rp_u(1,&ok); (void)rp_u(1,&ok); (void)rp_u(1,&ok);
    /* R4.2: the recorded profile, which this replay answers from. */
    {
        uint8_t encoded[VCPU_BYTES_MAX], id[32];
        const unsigned n=(unsigned)rp_u(2,&ok);
        if(n>sizeof(encoded)) ok=0;
        if(ok) rp_take(encoded,n,&ok);
        rp_take(id,32,&ok);
        if(ok && !vcpu_decode(encoded,n,&rp.profile)) ok=0;
        for(unsigned i=0;ok && i<32;i++) if(id[i]!=rp.profile.digest[i]) ok=0;
        rp.guarantee=(unsigned)rp_u(1,&ok);
        (void)rp_u(1,&ok); (void)rp_u(1,&ok);
    }
    if(!ok) { clear(&rp,sizeof(rp)); launch_refused("log-format"); return; }
    if(!vcpu_satisfiable(&rp.profile,&vcpu_native)) {
        clear(&rp,sizeof(rp)); launch_refused("cpu-profile-unsatisfiable"); return;
    }
    if(!rp.compare) {
        unsigned v[4], h[4]={0,0,0,0};
        uint8_t now[12], nowh[12];
        rec_cpuid(0,v);
        bytes(now,&v[1],4); bytes(now+4,&v[3],4); bytes(now+8,&v[2],4);
        rec_cpuid(1,v);
        const uint32_t sig=v[0];
        if((v[2]>>31)&1) rec_cpuid(0x40000000,h);
        bytes(nowh,&h[1],4); bytes(nowh+4,&h[2],4); bytes(nowh+8,&h[3],4);
        int same=sig==signature && cr0==machine_target.cr0 && cr4==machine_target.cr4 &&
                 xcr0==machine_target.xcr0 && efer==machine_target.efer;
        for(unsigned i=0;i<12;i++) same=same && now[i]==vendor[i] && nowh[i]==hyper[i];
        if(!same) { clear(&rp,sizeof(rp)); launch_refused("cpu-profile-differs"); return; }
    }
    const char *path=rp.argv[0];
    if(image) {
        if(image_n>GU_ARG_BYTES_MAX) { clear(&rp,sizeof(rp)); launch_refused("invalid-option"); return; }
        bytes(rp.path,image,image_n); rp.path[image_n]=0;
    } else rp_copy(rp.path,sizeof(rp.path),path);
    rp.active=1;
    serial_write("EIDOLON_REPLAY_BEGIN recording="); serial_dec(id,1);
    serial_write(rp.compare?" mode=compare":" mode=exact");
    serial_write(" image="); serial_write(rp.path);
    serial_write(rp.guarantee==REC_CONDITIONAL?" guarantee=conditional":" guarantee=exact");
    serial_write(" profile="); vcpu_id_write(&rp.profile);
    serial_write("\n");
    run_command(rp.path,0);
    if(!rp.sandbox) clear(&rp,sizeof(rp)); /* refused before it started */
}
/* In run_launch, once the image is open: exact mode admits only the
   recorded image. 0 refuses. */
static int replay_admit(gu_sandbox *s) {
    if(!rp.active || rp.sandbox) return 1;
    if(rp.compare) return 1;
    tw_sha h;
    uint8_t chunk[512], got[32];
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
    if(!readable) return 0;
    tw_sha_end(&h,got);
    for(unsigned i=0;i<32;i++) if(got[i]!=rp.image[i]) return 0;
    return 1;
}
/* In run_launch, once the launch state is built: what the original had. */
static void replay_setup(gu_sandbox *s) {
    if(!rp.active || rp.sandbox) return;
    rp.sandbox=s;
    s->launch.profile=&rp.profile;
    s->launch.args=rp.argv;
    s->launch.argc=rp.argc;
    s->launch.granted=rp.granted;
    s->launch.ncaps=rp.ncaps;
    bytes(s->launch.caps,rp.caps,sizeof(rp.caps[0])*rp.ncaps);
    s->launch.managed=(rp.granted&(GU_CAP_SPAWN|GU_CAP_THREADS))!=0 || s->launch.managed;
}
/* Replay R4.4: a replay mediates with what is exact on this machine:
   CPUID faulting where it is on, and stepping for every other start, so
   that a guarded image replays stepped even if it was recorded with the
   debug registers. The answers are the same either way (one policy, the
   recorded profile). */
static void replay_mediation(gu_sandbox *s) {
    if(replay_active(s)) s->launch.step_mode=GU_STEP_ALL;
}
/* Replay's own budgets (rule 4): the longest launch time, and the largest
   memory unless --memory names the replay's environment. The program is
   still told the original's (replay_startup). */
static void replay_budgets(uint64_t *time_ms,uint64_t *memory) {
    if(!rp.active || rp.sandbox) return;
    *time_ms=GU_LAUNCH_TIME_MAX_MS;
    *memory=rp.memory_override?rp.memory_override:GU_LAUNCH_MEMORY_MAX;
}
static void replay_startup(const gu_sandbox *s,uint64_t *time_ms,uint64_t *memory) {
    if(!replay_active(s)) return;
    *time_ms=rp.time_ms;
    *memory=rp.memory;
}
/* At the end: compare with the end record and report. */
static void replay_finish(gu_sandbox *s,const char *reason) {
    if(!rp.active || rp.sandbox!=s) return;
    int matched=0;
    if(!rp.diverged && !rp.environment) {
        /* Anything left before the end record is a divergence. */
        if(rp.next.kind || rp_advance()) {
            serial_write("EIDOLON_REPLAY_DIVERGED entry="); serial_dec(rp.entries+1,1);
            serial_write(" what=ended-early call="); rp_name(rp.next.op); serial_write("\n");
            rp.diverged=1;
        } else if(!rp.have_end) {
            rp.environment=1;
            serial_write(rp.invalidated?"EIDOLON_REPLAY_ENVIRONMENT reason=log-invalidated\n":
                                        "EIDOLON_REPLAY_ENVIRONMENT reason=log-partial\n");
        } else {
            const char *detail=s->launch.reason?s->launch.reason:"";
            const char *want=rp.end_detail;
            matched=equals(reason,rp.end_reason) && equals(detail,want) && s->launch.status==rp.end_status &&
                    s->launch.fault_address==rp.end_address;
            if(!matched && !equals(want,"out-of-memory") && equals(detail,"out-of-memory")) {
                /* Exhaustion the original did not meet: this machine's. */
                rp.environment=1;
                serial_write("EIDOLON_REPLAY_ENVIRONMENT reason=out-of-memory\n");
            } else if(!matched) {
                serial_write("EIDOLON_REPLAY_DIVERGED what=end expected="); serial_write(rp.end_reason);
                serial_write("/"); serial_write(want); serial_write(" got="); serial_write(reason);
                serial_write("/"); serial_write(detail); serial_write("\n");
            } else if(!rp.compare && rp.main && !rp.outside) {
                const gu_thread *t=rp.main;
                const uint64_t *a=(const uint64_t *)&rp.end_frame, *b=(const uint64_t *)&t->regs;
                for(unsigned i=0;i<22 && matched;i++)
                    if((i==19?(a[i]^b[i])&~(uint64_t)REC_FLAGS_RF:a[i]!=b[i])) { /* 19: flags, RF aside */
                        matched=0;
                        serial_write("EIDOLON_REPLAY_DIVERGED what=end-registers field="); serial_dec(i,1);
                        serial_write("\n");
                    }
                static uint8_t want_fx[GU_FX_BYTES], got_fx[GU_FX_BYTES];
                bytes(want_fx,rp.end_fx,GU_FX_BYTES); rec_fx_canonical(want_fx);
                bytes(got_fx,t->fx,GU_FX_BYTES); rec_fx_canonical(got_fx);
                for(unsigned i=0;i<GU_FX_BYTES && matched;i++)
                    if(want_fx[i]!=got_fx[i]) {
                        matched=0;
                        serial_write("EIDOLON_REPLAY_DIVERGED what=end-vector-state\n");
                    }
            }
        }
    }
    serial_write("EIDOLON_REPLAY_END recording="); serial_dec(rp.log->id,1);
    serial_write(rp.compare?" mode=compare":" mode=exact");
    serial_write(" entries="); serial_dec(rp.entries,1);
    serial_write(" result=");
    serial_write(matched?"matched":rp.environment?"environment":"diverged");
    if(rp.outside) serial_write(" end=outside");
    serial_write("\n");
    clear(&rp,sizeof(rp));
}
#endif
