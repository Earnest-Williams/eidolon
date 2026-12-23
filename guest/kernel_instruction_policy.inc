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

   The policy is the same whichever mechanism stopped it. The decoder
   reads legacy and REX prefixes, then the opcode. rdtsc and rdtscp are
   in the inventory too, but their mechanism (CR4.TSD, a #GP) has its
   own path, counter_instruction, because their answer is an input that
   a recording logs; a debug-register stop on one passes it on to that. */
#ifdef EIDOLON_RT_DEMAND
enum { INS_NONE, INS_CPUID, INS_XGETBV, INS_RDTSC, INS_RDTSCP, INS_RDRAND, INS_RDSEED,
       INS_RDPID, INS_XBEGIN };
enum { MED_ANSWERED, MED_INVALID, MED_PASS };
enum { MECH_GUARD=1, MECH_FAULT=2 };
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
    if(n<INS_BYTES && gu_rt_span(&sandbox->address_space,rip+n,INS_BYTES-n,GU_PERM_EXEC)) n=INS_BYTES;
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
#endif
