/* Replay R4.2: instruction policy, apart from the mechanisms that enforce
   it. docs/native-replay.md, "The instruction inventory", is the
   authoritative list of what a program can observe and what each is
   given; this file implements the rows that are mediated by decoding an
   instruction.

   A mechanism makes the instruction stop before it runs and calls
   ins_mediate with its own name:

   - MECH_GUARD: a debug-register breakpoint at a start the scan found.
   - MECH_FAULT: CPUID faulting (R4.3), where the CPU offers it: a #GP
     with error code 0 at a cpuid, wherever the cpuid is. ins_cpuid_stop
     tells such a #GP from the others when the thread stops, before the
     recorder sees it, so it is never logged as a counter read.
   - MECH_STEP: page stepping (R4.4), below: the instruction was decoded
     at the thread's rip, before it ran, on a page that holds a start.

   A future mechanism (VMX or SVM exits) is one more name: it stops an
   instruction before it runs and calls ins_mediate. Nothing in the policy,
   the profile or a recording depends on which name it is, apart from the
   counts on EIDOLON_LAUNCH_END and the header's informational mediation
   byte.

   The policy is the same whichever mechanism stopped it. The decoder
   reads legacy and REX prefixes, then the opcode. rdtsc and rdtscp are
   in the inventory too, but their mechanism (CR4.TSD, a #GP) has its
   own path, counter_instruction, because their answer is an input that
   a recording logs; a debug-register stop on one passes it on to that. */
#ifdef EIDOLON_RT_DEMAND
enum { INS_NONE, INS_CPUID, INS_XGETBV, INS_RDTSC, INS_RDTSCP, INS_RDRAND, INS_RDSEED,
       INS_RDPID, INS_XBEGIN };
enum { MED_ANSWERED, MED_INVALID, MED_PASS };
enum { MECH_GUARD=1, MECH_FAULT=2, MECH_STEP=3 };
enum { INS_BYTES=15 };
typedef struct { unsigned kind, length, locked, rep; } ins_decoded;

static int ins_prefix(uint8_t b) {
    return b==0x26 || b==0x2e || b==0x36 || b==0x3e || b==0x64 || b==0x65 || b==0x66 ||
           b==0x67 || b==0xf0 || b==0xf2 || b==0xf3 || (b>=0x40 && b<=0x4f);
}
static ins_decoded ins_decode(const uint8_t *b,unsigned n) {
    ins_decoded d={INS_NONE,0,0,0};
    unsigned i=0, opsize=0;
    while(i<n && ins_prefix(b[i])) {
        d.locked|=b[i]==0xf0; d.rep|=b[i]==0xf3; opsize|=b[i]==0x66;
        ++i;
    }
    if(i+1<n && b[i]==0x0f && b[i+1]==0xa2) { d.kind=INS_CPUID; d.length=i+2; }
    else if(i+1<n && b[i]==0x0f && b[i+1]==0x31) { d.kind=INS_RDTSC; d.length=i+2; }
    else if(i+2<n && b[i]==0x0f && b[i+1]==0x01 && b[i+2]==0xf9) { d.kind=INS_RDTSCP; d.length=i+3; }
    else if(i+2<n && b[i]==0x0f && b[i+1]==0x01 && b[i+2]==0xd0) { d.kind=INS_XGETBV; d.length=i+3; }
    else if(i+2<n && b[i]==0x0f && b[i+1]==0xc7 && b[i+2]>>6==3 && ((b[i+2]>>3)&7)>=6) {
        d.kind=((b[i+2]>>3)&7)==6?INS_RDRAND:d.rep?INS_RDPID:INS_RDSEED;
        d.length=i+3;
    } else if(i+1<n && b[i]==0xc7 && b[i+1]==0xf8) { d.kind=INS_XBEGIN; d.length=i+2+(opsize?2:4); }
    return d;
}
/* The instruction at rip, up to INS_BYTES: the core fetched rip's page,
   and the next page needs the address space's word. */
static unsigned ins_fetch(gu_sandbox *sandbox,uint64_t cr3,uint64_t rip,uint8_t b[INS_BYTES]) {
    const uint64_t left=PAGE-(rip&(PAGE-1));
    unsigned n=left<INS_BYTES?(unsigned)left:INS_BYTES;
    if(n<INS_BYTES && gu_rt_code_span(&sandbox->address_space,rip+n,INS_BYTES-n)) n=INS_BYTES;
    uint64_t kernel;
    __asm__ volatile("mov %%cr3,%0; mov %1,%%cr3":"=&r"(kernel):"r"(cr3):"memory");
    const volatile uint8_t *at=(const volatile uint8_t *)(uintptr_t)rip;
    for(unsigned i=0;i<n;i++) b[i]=at[i];
    __asm__ volatile("mov %0,%%cr3"::"r"(kernel):"memory");
    return n;
}
/* 1 if this stop is ring-3 cpuid faulting: a #GP with error code 0 at a
   cpuid, on a machine where cpuid faults. */
static int ins_cpuid_stop(gu_sandbox *sandbox,uint64_t cr3,const struct frame *r) {
    if(!gu_rt_cpuid_faults || r->vec!=13 || r->error) return 0;
    uint8_t b[INS_BYTES];
    return ins_decode(b,ins_fetch(sandbox,cr3,r->rip,b)).kind==INS_CPUID;
}
/* The policy: answered (rip advanced), invalid (the program ends as on a
   CPU without the instruction), or pass (run it once, with RF set). */
static unsigned ins_policy(gu_sandbox *sandbox,uint64_t cr3,struct frame *r) {
    uint8_t b[INS_BYTES];
    const ins_decoded d=ins_decode(b,ins_fetch(sandbox,cr3,r->rip,b));
    if(d.kind==INS_NONE || d.kind==INS_RDTSC || d.kind==INS_RDTSCP) return MED_PASS;
    if(d.locked) return MED_INVALID;
    const vcpu_profile *p=vcpu_of(sandbox);
    if(d.kind==INS_CPUID) {
        uint32_t out[4];
        vcpu_answer(p,(uint32_t)r->rax,(uint32_t)r->rcx,out);
        r->rax=out[0]; r->rbx=out[1]; r->rcx=out[2]; r->rdx=out[3];
        r->rip+=d.length;
        return MED_ANSWERED;
    }
    if(d.kind==INS_XGETBV) {
        /* XCR0 as the profile promises it; any other register is one this
           CPU, as the profile describes it, does not have. */
        if((uint32_t)r->rcx!=0 || !(p->cr4&CR4_OSXSAVE)) return MED_INVALID;
        r->rax=(uint32_t)p->xcr0; r->rdx=(uint32_t)(p->xcr0>>32);
        r->rip+=d.length;
        return MED_ANSWERED;
    }
    return MED_INVALID; /* rdrand, rdseed, rdpid, xbegin: absent from the profile */
}
static unsigned ins_mediate(gu_sandbox *sandbox,uint64_t cr3,struct frame *r,unsigned mechanism) {
    const unsigned result=ins_policy(sandbox,cr3,r);
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(result!=MED_PASS && mechanism<sizeof(sandbox->launch.mediated)/sizeof(sandbox->launch.mediated[0]))
        ++sandbox->launch.mediated[mechanism];
#else
    (void)mechanism;
#endif
    return result;
}
/* Replay R4.4: page stepping.

   Which pages are stepped is the launch's CPU mode's choice
   (guard_mechanism, runtime.c): every page with a start in exact mode
   (recordings and replays), the pages the debug registers do not cover
   in virtual mode, none in native mode. Every stepped page holding a start is mapped without execute permission
   (runtime.c); every other executable page holds no candidate byte
   pattern at any offset, so the scan is a conservative filter, not the
   boundary: what is mediated is decided by decoding the instruction the
   thread is about to run.

   - Entry. A thread that fetches from a stepped page takes a #PF
     (present, user, instruction fetch). step_after marks it stepping;
     no instruction on that page has run.
   - Each instruction. Before every resume of a stepping thread,
     step_before decodes the instruction at rip, up to 15 bytes, across
     pages. If none of those bytes is on a stepped page the thread leaves
     stepping and runs natively. A mediated instruction (the policy's
     list), pushf, popf and iret are never run: the thread stops without
     resuming (STEP_SERVICE) and worker_step answers or emulates it. Any
     other instruction runs alone: execute permission is granted on its
     stepped pages, TF is set, and after the single-step trap step_after
     takes the permission back. One instruction, so permission on a page
     never lets a second one run.
   - Transparency. TF is set only inside gu_resume; outside it the saved
     flags hold the program's own TF, so no call, recording, report or
     emulated pushf ever sees ours. pushf, popf and iret are the
     instructions that read or write TF, and they are emulated.
   - mov to SS delays the single-step trap past the next instruction. A
     register load of the selector SS already holds is emulated (nothing
     a program can see changes), so it leaves no shadow. For any other
     load the instruction after it is decoded too: if it is one stepping
     must not run, the recording is invalidated (mov-ss-shadow) and both
     run.
   - What stepping does not handle invalidates the recording, never
     silently: a program that sets TF itself (program-trap-flag), an iret
     form other than a 64-bit return to the program's own selectors
     (iret-form), and an emulation that could not read or write the stack
     but whose instruction then completed (emulation-fallback).
   - Concurrency. Execute permission lives in page tables every thread of
     the sandbox shares, so a stepped sandbox runs one thread at a time,
     on any core (worker_hardware_step). Grant and take-back happen in
     kernel mode on the core that runs the thread; every entry to and
     exit from ring 3 writes CR3, and PCID is off, so no core keeps a
     translation across them.
   - Invariant, checked at every stop of a stepped sandbox: every stepped
     page is mapped without execute permission (gu_rt_step_sealed). A
     breach invalidates the recording (unsealed) and is counted on
     EIDOLON_LAUNCH_END (step-unsealed=N). */
enum { STEP_KIND_OTHER, STEP_KIND_MEDIATED, STEP_KIND_PUSHF, STEP_KIND_POPF, STEP_KIND_IRET,
       STEP_KIND_MOVSS, STEP_KIND_INT1 };
enum { STEP_RUN, STEP_NATIVE, STEP_SERVICE, STEP_AGAIN };
enum { STEP_VEC=0x100, FLAGS_TF=1u<<8, FLAGS_RF=1u<<16 };
#ifdef EIDOLON_LAUNCH_RESIDENT
static void record_invalidate(gu_sandbox *,const char *);
#define STEP_INVALIDATE(s,why) record_invalidate((s),(why))
#else
#define STEP_INVALIDATE(s,why) ((void)(s),(void)(why))
#endif
typedef struct { unsigned kind, length, opsize, rexw, rexb, modrm_rm, modrm_mod; } step_decoded;
/* The length of a ModRM operand from b[0] (the ModRM byte); 0 if short. */
static unsigned step_modrm_length(const uint8_t *b,unsigned n) {
    if(!n) return 0;
    const unsigned mod=b[0]>>6, rm=b[0]&7;
    unsigned len=1;
    if(mod!=3 && rm==4) {
        if(n<2) return 0;
        ++len;
        if(mod==0 && (b[1]&7)==5) len+=4;
    }
    if(mod==1) len+=1;
    else if(mod==2) len+=4;
    else if(mod==0 && rm==5) len+=4;
    return len<=n?len:0;
}
static step_decoded step_decode(const uint8_t *b,unsigned n) {
    step_decoded d={STEP_KIND_OTHER,0,0,0,0,0,0};
    const ins_decoded m=ins_decode(b,n);
    if(m.kind!=INS_NONE && m.kind!=INS_RDTSC && m.kind!=INS_RDTSCP) {
        d.kind=STEP_KIND_MEDIATED; d.length=m.length;
        return d;
    }
    unsigned i=0;
    while(i<n && ins_prefix(b[i])) {
        d.opsize|=b[i]==0x66;
        /* REX counts only right before the opcode. */
        d.rexw=b[i]>=0x40 && b[i]<=0x4f?(b[i]>>3)&1:0;
        d.rexb=b[i]>=0x40 && b[i]<=0x4f?b[i]&1:0;
        ++i;
    }
    if(i>=n) return d;
    if(b[i]==0x9c) { d.kind=STEP_KIND_PUSHF; d.length=i+1; }
    else if(b[i]==0x9d) { d.kind=STEP_KIND_POPF; d.length=i+1; }
    else if(b[i]==0xcf) { d.kind=STEP_KIND_IRET; d.length=i+1; }
    else if(b[i]==0xf1) { d.kind=STEP_KIND_INT1; d.length=i+1; }
    else if(b[i]==0x8e && i+1<n && ((b[i+1]>>3)&7)==2) {
        const unsigned m_len=step_modrm_length(b+i+1,n-i-1);
        if(m_len) {
            d.kind=STEP_KIND_MOVSS; d.length=i+1+m_len;
            d.modrm_rm=(b[i+1]&7)|(d.rexb<<3); d.modrm_mod=b[i+1]>>6;
        }
    }
    return d;
}
/* Whether any of the n bytes at v is on a stepped page. */
static int step_touches(const gu_address_space *a,uint64_t v,unsigned n) {
    return n && (gu_rt_step_page(a,v) || gu_rt_step_page(a,v+n-1));
}
/* Grant execute permission on the stepped pages of n bytes at v. */
static void step_grant(gu_address_space *a,gu_thread *t,uint64_t v,unsigned n) {
    for(uint64_t q=v&~(uint64_t)(PAGE-1);q<v+n;q+=PAGE)
        if(t->step_granted_n<sizeof(t->step_granted)/sizeof(t->step_granted[0]) && gu_rt_step_grant(a,q,1))
            t->step_granted[t->step_granted_n++]=q;
}
/* A general register by its encoding (0 rax, 1 rcx, ... 15 r15). */
static uint64_t step_register(const struct frame *r,unsigned n) {
    switch(n&15) {
    case 0: return r->rax; case 1: return r->rcx; case 2: return r->rdx; case 3: return r->rbx;
    case 4: return r->rsp; case 5: return r->rbp; case 6: return r->rsi; case 7: return r->rdi;
    case 8: return r->r8; case 9: return r->r9; case 10: return r->r10; case 11: return r->r11;
    case 12: return r->r12; case 13: return r->r13; case 14: return r->r14; default: return r->r15;
    }
}
static unsigned step_next(gu_sandbox *,gu_thread *,uint64_t);
/* Before resuming a stepping thread. */
static unsigned step_before(gu_sandbox *s,gu_thread *t,uint64_t cr3) {
    for(;;) {
        const unsigned how=step_next(s,t,cr3);
        if(how!=STEP_AGAIN) return how;
    }
}
/* One decision; STEP_AGAIN when a load of SS with the selector SS already
   holds was emulated and the next instruction must be decided. */
static unsigned step_next(gu_sandbox *s,gu_thread *t,uint64_t cr3) {
    gu_address_space *a=&s->address_space;
    struct frame *r=&t->regs;
    uint8_t b[2*INS_BYTES];
    /* rip has not been fetched yet: if it is not code, the fetch faults
       natively, as it would anyway. */
    if(!gu_rt_code_span(a,r->rip,1)) { t->stepping=0; return STEP_NATIVE; }
    const unsigned n=ins_fetch(s,cr3,r->rip,b);
    if(!step_touches(a,r->rip,n)) { t->stepping=0; return STEP_NATIVE; }
    if(r->flags&FLAGS_TF) STEP_INVALIDATE(s,"program-trap-flag");
    const step_decoded d=step_decode(b,n);
    if(d.kind==STEP_KIND_MEDIATED || d.kind==STEP_KIND_PUSHF || d.kind==STEP_KIND_POPF ||
       d.kind==STEP_KIND_IRET) {
        if(!t->step_native) {
            t->step_kind=d.kind;
            return STEP_SERVICE;
        }
    }
    if(d.kind==STEP_KIND_MOVSS && d.modrm_mod==3 &&
       (uint16_t)step_register(r,d.modrm_rm)==(uint16_t)r->ss) {
        /* Reloading the selector SS holds changes nothing a program can
           see, and emulating it leaves no shadow for the next one. */
        r->rip+=d.length;
        return STEP_AGAIN;
    }
    unsigned window=n;
    if(d.kind==STEP_KIND_MOVSS && d.length<n) {
        /* The trap comes after the next instruction: decode it too. */
        uint8_t c[INS_BYTES];
        const unsigned m=ins_fetch(s,cr3,r->rip+d.length,c);
        const step_decoded next=step_decode(c,m);
        if(next.kind!=STEP_KIND_OTHER) STEP_INVALIDATE(s,"mov-ss-shadow");
        window=d.length+m;
    }
    t->step_granted_n=0;
    step_grant(a,t,r->rip,window);
    t->step_tf=(unsigned)(r->flags&FLAGS_TF);
    t->step_int1=d.kind==STEP_KIND_INT1;
    t->step_rip=r->rip;
    r->flags|=FLAGS_TF;
    return STEP_RUN;
}
#ifdef EIDOLON_LAUNCH_RESIDENT
/* Where stepping spends: a count per page, keeping the busiest eight
   (an approximation once more than eight pages are stepped). */
static void step_count(gu_sandbox *s,uint64_t rip) {
    launch_state *l=&s->launch;
    const uint64_t page=rip&~(uint64_t)(PAGE-1);
    ++l->stepped;
    unsigned least=0;
    for(unsigned i=0;i<8;i++) {
        if(l->step_pages[i].page==page && l->step_pages[i].count) { ++l->step_pages[i].count; return; }
        if(l->step_pages[i].count<l->step_pages[least].count) least=i;
    }
    l->step_pages[least].page=page;
    l->step_pages[least].count=1;
}
#endif
/* After gu_resume returns for a thread that was stepping, or that may
   have entered a stepped page. 1 to resume again at once (an ordinary
   instruction completed, or the thread just entered stepping). */
static int step_after(gu_sandbox *s,gu_thread *t,uint64_t cr2) {
    gu_address_space *a=&s->address_space;
    struct frame *r=&t->regs;
    const int ran=t->stepping && t->step_ran;
    t->step_ran=0;
    if(ran) {
#if defined(EIDOLON_STEP_INJECT_UNSEALED) && defined(EIDOLON_LAUNCH_RESIDENT)
        /* Fault injection (tests only): the first time in a launch that a
           stepped instruction leaves the stepped pages, its page's revoke
           is lost, as a kernel bug might lose it: nothing later in that
           stepping run would seal it again, so the sealed check below must
           catch it and seal it. */
        unsigned from=0;
        if(!s->launch.step_injected && t->step_granted_n && !gu_rt_step_page(a,r->rip)) {
            s->launch.step_injected=1;
            from=1;
        }
#else
        const unsigned from=0;
#endif
        for(unsigned i=from;i<t->step_granted_n;i++) (void)gu_rt_step_grant(a,t->step_granted[i],0);
        t->step_granted_n=0;
        r->flags=(r->flags&~(uint64_t)FLAGS_TF)|t->step_tf;
    }
    if(a->guard.stepped && !gu_rt_step_sealed(a)) {
        /* A stepped page left executable would run its instructions
           unmediated: the recording can no longer promise anything, and
           the pages are sealed again so the program still sees the
           virtual CPU. */
        STEP_INVALIDATE(s,"unsealed");
        gu_rt_step_reseal(a);
#ifdef EIDOLON_LAUNCH_RESIDENT
        ++s->launch.step_unsealed;
#endif
    }
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(ran) step_count(s,t->step_rip);
#endif
    /* The step's own trap: DR6.BS. Under nested KVM on some Intel hosts
       (GitHub runners, Xeon 8573C, 24 December 2026) a single-step #DB
       arrives now and then with BS clear in the DR6 the guest reads, the
       instruction completed. With no breakpoint hit (B0-B3 clear) and no
       int1 stepped (whose #DB is the program's), a #DB after a stepped
       instruction can only be its trap, and is taken as one. */
    const int bs=(t->guard_dr6&(UINT64_C(1)<<14))!=0;
    const int lost=ran && r->vec==1 && !bs && !(t->guard_dr6&0xf) && !t->step_int1;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(lost) ++s->launch.step_dr6_lost;
#endif
    if(ran && r->vec==1 && (bs || lost)) {
        if(t->step_native) {
            /* An instruction stepping emulates ran natively and completed. */
            t->step_native=0;
            if(r->rip!=t->step_rip) STEP_INVALIDATE(s,"emulation-fallback");
        }
        return !t->step_tf; /* the program's own TF: its trap is its own */
    }
    if(!t->stepping && r->vec==14 && (r->error&0x15)==0x15 && !(r->error&2) &&
       gu_rt_step_page(a,cr2)) {
        t->stepping=1;
        return 1;
    }
    return 0;
}
/* worker_step's part: answer or emulate what step_before would not run.
   1 to resume, 0 when the program ended (fault called). */
static int step_service(gu_sandbox *s,gu_thread *t,uint64_t cr3) {
    gu_address_space *a=&s->address_space;
    struct frame *r=&t->regs;
    const unsigned kind=t->step_kind;
    t->step_kind=0;
    r->vec=0;
    if(kind==STEP_KIND_MEDIATED) {
        const unsigned hit=ins_mediate(s,cr3,r,MECH_STEP);
        if(hit==MED_INVALID) { fault(s,"invalid-instruction"); return 0; }
        return 1;
    }
    uint8_t b[INS_BYTES];
    const step_decoded d=step_decode(b,ins_fetch(s,cr3,r->rip,b));
    const unsigned width=d.opsize?2:8;
    const uint64_t keep=UINT64_C(0x244dd5); /* CF PF AF ZF SF TF DF OF NT AC ID */
    if(d.kind==STEP_KIND_PUSHF) {
        uint8_t *at=gu_rt_user_bytes(a,r->rsp-width,width,1);
        if(!at && gu_rt_fault(a,r->rsp-width,6)==GU_RT_FAULT_RETRY) at=gu_rt_user_bytes(a,r->rsp-width,width,1);
        if(!at) { t->step_native=1; return 1; }
        const uint64_t image=r->flags&~(uint64_t)(FLAGS_RF|(UINT64_C(1)<<17));
        bytes(at,&image,width);
        r->rsp-=width; r->rip+=d.length;
        return 1;
    }
    if(d.kind==STEP_KIND_POPF) {
        const uint8_t *at=gu_rt_user_bytes(a,r->rsp,width,0);
        if(!at && gu_rt_fault(a,r->rsp,4)==GU_RT_FAULT_RETRY) at=gu_rt_user_bytes(a,r->rsp,width,0);
        if(!at) { t->step_native=1; return 1; }
        uint64_t value=0;
        bytes(&value,at,width);
        const uint64_t mask=width==2?keep&0xffff:keep;
        r->flags=((r->flags&~mask)|(value&mask)|2)&~(uint64_t)FLAGS_RF;
        r->rsp+=width; r->rip+=d.length;
        if(r->flags&FLAGS_TF) STEP_INVALIDATE(s,"program-trap-flag");
        return 1;
    }
    if(d.kind==STEP_KIND_IRET) {
        const uint8_t *at=d.rexw && !d.opsize?gu_rt_user_bytes(a,r->rsp,40,0):0;
        uint64_t f[5]={0};
        if(at) bytes(f,at,sizeof(f));
        /* A return the CPU would refuse (#GP) is left to the CPU. */
        const int canonical=f[0]<UINT64_C(0x800000000000) && f[3]<UINT64_C(0x800000000000);
        if(!at || f[1]!=r->cs || f[4]!=r->ss || !canonical) {
            /* Run it as it is, stepped; whatever it does is outside the
               recording's promise. */
            STEP_INVALIDATE(s,"iret-form");
            t->step_native=1;
            return 1;
        }
        r->rip=f[0];
        r->flags=((r->flags&~keep)|(f[2]&keep)|2)&~(uint64_t)FLAGS_RF;
        r->rsp=f[3];
        if(r->flags&FLAGS_TF) STEP_INVALIDATE(s,"program-trap-flag");
        return 1;
    }
    return 1; /* decoded differently now (the code cannot change): run it */
}
#endif
