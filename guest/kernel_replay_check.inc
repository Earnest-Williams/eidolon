/* Replay R0's invariant checker (docs/native-replay.md). A test build
   only: around every call it checks that the kernel changed no register
   but %rax, and no mapped user page outside the calling thread's mailbox.
   Replay (R1 to R3) rests on that: a log entry records only %rax and the
   mailbox, so any other change would be a result the log cannot restore.

   Every resume of a ring-3 thread passes worker_enter, on the boot
   processor and on an application processor. A thread that leaves on a
   call (vector 128) has its registers, vector state, selectors and FS
   base copied, and a digest taken of its address space's user pages; the
   next resume of that thread compares them, however the call completed:
   in the dispatcher, on an application processor's fast path, or later
   (a line or key delivered to a job, a key wait that expired, a child
   that ended). Those later completions are counted by kind.

   The page digest is a sum over nonzero 4 KiB pages of a hash of the
   page's address and bytes. A page of zeros counts as absent, so pages a
   map call adds, or zero pages the kernel reclaims, do not change it.
   Left out: the main thread's mailbox, the secondary threads' region
   (their mailboxes and stacks), and the range a GU_VM_UNMAP names. Pages
   are compared only while the sandbox has one thread, because another
   thread of the same program may write memory before the caller resumes.
   Registers are compared always. */
#ifdef EIDOLON_REPLAY_CHECK
#if !defined(EIDOLON_RT_DEMAND) || !defined(EIDOLON_AP_EXEC) || !defined(EIDOLON_GUEST_NATIVE)
#error "the replay invariant checker is for the native demand-paged AP build"
#endif
enum { REPLAY_LINE=1, REPLAY_KEY, REPLAY_KEY_EXPIRED, REPLAY_CHILD, REPLAY_KINDS };
/* Test only: a kernel that breaks the invariant on request (RDI 1: change
   %rbx; 2: change the user byte at RSI; 3: change %xmm0's saved bytes), so
   the gate can show the checker reports what it is for. */
enum { GU_REPLAY_BREAK=250 };
static uint64_t replay_calls, replay_pages, replay_ap, replay_broken;
static uint64_t replay_ops[4], replay_deferred[REPLAY_KINDS];
#define REPLAY_DEFERRED(t,kind) ((t)->call_deferred=(kind))
#define REPLAY_PTE_ADDR UINT64_C(0x000ffffffffff000)
#define REPLAY_MAIL_END (GU_MAIL+(sizeof(gu_mail)+PAGE-1)/PAGE*PAGE)
#define REPLAY_THREADS_END (GU_THREAD_BASE+GU_EXTRA_THREADS*GU_THREAD_STRIDE)

static uint64_t replay_page(uint64_t va,const uint64_t *p) {
    uint64_t h=UINT64_C(0xcbf29ce484222325), any=0;
    for(unsigned i=0;i<PAGE/8;i++) { any|=p[i]; h=(h^p[i])*UINT64_C(0x100000001b3); }
    if(!any) return 0;
    uint64_t x=h^(va*UINT64_C(0x9e3779b97f4a7c15));
    x=(x^(x>>30))*UINT64_C(0xbf58476d1ce4e5b9);
    x=(x^(x>>27))*UINT64_C(0x94d049bb133111eb);
    return x^(x>>31);
}
typedef struct { uint64_t sum, skip_from, skip_to; unsigned pages; } replay_walk;
static void replay_span(replay_walk *w,uint64_t va,uint64_t phys,uint64_t n) {
    for(uint64_t i=0;i<n;i++,va+=PAGE,phys+=PAGE) {
        if(va>=GU_MAIL && va<REPLAY_MAIL_END) continue;
        if(va>=GU_THREAD_BASE && va<REPLAY_THREADS_END) continue;
        if(va>=w->skip_from && va<w->skip_to) continue;
        w->sum+=replay_page(va,(const uint64_t *)(uintptr_t)phys);
        ++w->pages;
    }
}
/* Page-table frames and user frames are reached through the kernel's
   identity map, as gu_rt_mail_copy reaches the mailbox frames. */
static void replay_digest(uint64_t cr3,replay_walk *w) {
    const uint64_t *l4=(const uint64_t *)(uintptr_t)(cr3&REPLAY_PTE_ADDR);
    for(unsigned a=0;a<256;a++) {
        if((l4[a]&5)!=5) continue;
        const uint64_t *l3=(const uint64_t *)(uintptr_t)(l4[a]&REPLAY_PTE_ADDR);
        for(unsigned b=0;b<512;b++) {
            const uint64_t va3=((uint64_t)a<<39)|((uint64_t)b<<30);
            if((l3[b]&5)!=5) continue;
            if(l3[b]&0x80) { replay_span(w,va3,l3[b]&UINT64_C(0x000fffffc0000000),512*512); continue; }
            const uint64_t *l2=(const uint64_t *)(uintptr_t)(l3[b]&REPLAY_PTE_ADDR);
            for(unsigned c=0;c<512;c++) {
                const uint64_t va2=va3|((uint64_t)c<<21);
                if((l2[c]&5)!=5) continue;
                if(l2[c]&0x80) { replay_span(w,va2,l2[c]&UINT64_C(0x000fffffffe00000),512); continue; }
                const uint64_t *l1=(const uint64_t *)(uintptr_t)(l2[c]&REPLAY_PTE_ADDR);
                for(unsigned d=0;d<512;d++)
                    if((l1[d]&5)==5) replay_span(w,va2|((uint64_t)d<<12),l1[d]&REPLAY_PTE_ADDR,1);
            }
        }
    }
}
static void replay_open(gu_sandbox *s,gu_thread *t,uint64_t cr3) {
    t->call_open=0;
    if(t->regs.vec!=128) return;
    bytes(&t->call_regs,&t->regs,sizeof(t->call_regs));
    bytes(t->call_fx,t->fx,GU_FX_BYTES);
    t->call_fs_base=t->fs_base;
    t->call_sel[0]=t->ds; t->call_sel[1]=t->es; t->call_sel[2]=t->fs; t->call_sel[3]=t->gs;
    t->call_deferred=0;
    replay_walk w={0,0,0,0};
    if(t->regs.rax==GU_VM_UNMAP) {
        w.skip_from=t->regs.rdi&~(uint64_t)(PAGE-1);
        w.skip_to=t->regs.rdi+t->regs.rsi<t->regs.rdi?UINT64_MAX:t->regs.rdi+t->regs.rsi;
    }
    t->call_skip_from=w.skip_from; t->call_skip_to=w.skip_to;
    t->call_pages=!gu_rt_thread_frames(&s->address_space);
    if(t->call_pages) { replay_digest(cr3,&w); t->call_digest=w.sum; }
    t->call_open=1;
}
static void replay_broke(const gu_thread *t,const char *what) {
    __atomic_fetch_add(&replay_broken,1,__ATOMIC_RELAXED);
    serial_write("EIDOLON_REPLAY_BROKEN op="); serial_dec(t->call_regs.rax,1);
    serial_write(" changed="); serial_write(what); serial_write("\n");
}
static void replay_close(gu_sandbox *s,gu_thread *t,uint64_t cr3,int ap) {
    if(!t->call_open) return;
    t->call_open=0;
    const struct frame *a=&t->call_regs, *b=&t->regs;
    const uint64_t before[]={a->rbx,a->rcx,a->rdx,a->rbp,a->rsi,a->rdi,a->r8,a->r9,a->r10,
                             a->r11,a->r12,a->r13,a->r14,a->r15,a->rip,a->cs,a->flags,a->rsp,a->ss};
    const uint64_t after[]={b->rbx,b->rcx,b->rdx,b->rbp,b->rsi,b->rdi,b->r8,b->r9,b->r10,
                            b->r11,b->r12,b->r13,b->r14,b->r15,b->rip,b->cs,b->flags,b->rsp,b->ss};
    static const char *const names[]={"rbx","rcx","rdx","rbp","rsi","rdi","r8","r9","r10",
                                      "r11","r12","r13","r14","r15","rip","cs","rflags","rsp","ss"};
    _Static_assert(sizeof(before)==sizeof(names)/sizeof(names[0])*8,"one name per register");
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)
        if(before[i]!=after[i]) replay_broke(t,names[i]);
    for(unsigned i=0;i<GU_FX_BYTES;i++)
        if(t->call_fx[i]!=t->fx[i]) { replay_broke(t,"vector-state"); break; }
    if(t->call_fs_base!=t->fs_base) replay_broke(t,"fs-base");
    if(t->call_sel[0]!=t->ds || t->call_sel[1]!=t->es || t->call_sel[2]!=t->fs || t->call_sel[3]!=t->gs)
        replay_broke(t,"selectors");
    if(t->call_pages && !gu_rt_thread_frames(&s->address_space)) {
        replay_walk w={0,t->call_skip_from,t->call_skip_to,0};
        replay_digest(cr3,&w);
        if(w.sum!=t->call_digest) replay_broke(t,"user-memory");
        __atomic_fetch_add(&replay_pages,w.pages,__ATOMIC_RELAXED);
    }
    const uint64_t op=a->rax;
    if(op<256) __atomic_fetch_or(&replay_ops[op/64],UINT64_C(1)<<(op%64),__ATOMIC_RELAXED);
    if(t->call_deferred && t->call_deferred<REPLAY_KINDS)
        __atomic_fetch_add(&replay_deferred[t->call_deferred],1,__ATOMIC_RELAXED);
    if(ap) __atomic_fetch_add(&replay_ap,1,__ATOMIC_RELAXED);
    __atomic_fetch_add(&replay_calls,1,__ATOMIC_RELAXED);
}
/* The kernel bug the gate plants on purpose; see GU_REPLAY_BREAK. */
static void replay_break(gu_sandbox *s,struct frame *regs,gu_thread *t,uint64_t cr3) {
    (void)s;
    if(regs->rdi==1) regs->rbx^=1;
    else if(regs->rdi==3) t->fx[160]^=1; /* XMM0's first byte, FXSAVE layout */
    else if(regs->rdi==2) {
        uint64_t kernel;
        __asm__ volatile("mov %%cr3,%0; mov %1,%%cr3":"=&r"(kernel):"r"(cr3):"memory");
        *(volatile uint8_t *)(uintptr_t)regs->rsi^=1;
        __asm__ volatile("mov %0,%%cr3"::"r"(kernel):"memory");
    }
}
static void replay_report(void) {
    serial_write("EIDOLON_REPLAY_CHECKED calls="); serial_dec(replay_calls,1);
    serial_write(" broken="); serial_dec(replay_broken,1);
    serial_write(" ap="); serial_dec(replay_ap,1);
    serial_write(" pages="); serial_dec(replay_pages,1);
    serial_write(" line="); serial_dec(replay_deferred[REPLAY_LINE],1);
    serial_write(" key="); serial_dec(replay_deferred[REPLAY_KEY],1);
    serial_write(" key-expired="); serial_dec(replay_deferred[REPLAY_KEY_EXPIRED],1);
    serial_write(" child="); serial_dec(replay_deferred[REPLAY_CHILD],1);
    serial_write(" ops=");
    for(unsigned i=4;i--;) serial_hex_width(replay_ops[i],16);
    serial_write("\n");
}
#else
#define REPLAY_DEFERRED(t,kind) ((void)0)
#endif
/* Every resume of a ring-3 thread, on any core, passes here: the
   invariant checker (test kernel) and the recorder (R1) observe each
   call from both sides of it. */
#ifdef EIDOLON_RT_DEMAND
/* Replay R4: the guard's instruction breakpoints are this sandbox's,
   loaded on whichever core runs it and cleared when it leaves, so no
   other code meets them. DR6 is read on the same core. */
static int guard_load(const gu_sandbox *s) {
    const gu_address_space *a=&s->address_space;
    if(!a->guard.dr_count) return 0;
    uint64_t dr7=0;
    for(unsigned i=0;i<a->guard.dr_count;i++) dr7|=UINT64_C(1)<<(2*i);
    const uint64_t d0=a->guard.start[0],d1=a->guard.start[1],d2=a->guard.start[2],d3=a->guard.start[3];
    __asm__ volatile("mov %0,%%db0; mov %1,%%db1; mov %2,%%db2; mov %3,%%db3"
                     ::"r"(d0),"r"(d1),"r"(d2),"r"(d3));
    __asm__ volatile("mov %0,%%db7"::"r"(dr7));
    return 1;
}
static void guard_unload(gu_thread *t,int loaded) {
    if(!loaded && t->regs.vec!=1) return;
    uint64_t dr6=0;
    if(t->regs.vec==1) __asm__ volatile("mov %%db6,%0":"=r"(dr6));
    t->guard_dr6=dr6;
    const uint64_t zero=0,clear6=UINT64_C(0xffff0ff0);
    __asm__ volatile("mov %0,%%db7; mov %1,%%db6"::"r"(zero),"r"(clear6));
}
#define GUARD_LOAD(s) guard_load(s)
#define GUARD_UNLOAD(t,loaded) guard_unload((t),(loaded))
#define CPUID_STOP(s,t,cr3) ((t)->cpuid_stop=ins_cpuid_stop((s),(cr3),&(t)->regs))
#define STEPPING 1
#else
#define GUARD_LOAD(s) 0
#define GUARD_UNLOAD(t,loaded) ((void)(loaded))
#define CPUID_STOP(s,t,cr3) ((void)0)
#endif
static void worker_enter(gu_sandbox *s,gu_thread *t,uint64_t cr3,int ap) {
#ifdef EIDOLON_REPLAY_CHECK
    replay_close(s,t,cr3,ap);
#endif
    RECORD_CLOSE(s,t);
#ifdef STEPPING
    /* Replay R4.4: a stepping thread runs one instruction per resume, and
       ordinary ones are stepped here, without leaving this loop. */
    for(;;) {
        if(t->stepping) {
            const unsigned how=step_before(s,t,cr3);
            if(how==STEP_SERVICE) {
                /* Not run: worker_step answers or emulates it. */
                t->regs.vec=STEP_VEC; t->regs.error=0; t->guard_dr6=0;
                break;
            }
            t->step_ran=how==STEP_RUN;
        }
        const int guarded=GUARD_LOAD(s);
#ifdef EIDOLON_LAUNCH_RESIDENT
        const int native=gu_rt_cpuid_faults && s->launch.cpu_mode==GU_MEDIATE_NATIVE;
#else
        const int native=0;
#endif
        if(native) cpuid_fault_set(0);
        gu_resume(t,cr3);
        if(native) cpuid_fault_set(1);
        GUARD_UNLOAD(t,guarded);
        uint64_t cr2=0;
        if(t->regs.vec==14) __asm__ volatile("mov %%cr2,%0":"=r"(cr2));
        if(!step_after(s,t,cr2)) break;
    }
#else
    const int guarded=GUARD_LOAD(s);
    gu_resume(t,cr3);
    GUARD_UNLOAD(t,guarded);
#endif
    CPUID_STOP(s,t,cr3);
    RECORD_OPEN(s,t);
#ifdef EIDOLON_REPLAY_CHECK
    replay_open(s,t,cr3);
#endif
    (void)s; (void)cr3; (void)ap;
}
