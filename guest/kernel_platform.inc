static void bytes(void *out,const void *in,size_t n) {
#ifdef EIDOLON_GUEST_NATIVE
    gu_copy_bytes(out,in,n);
#else
    volatile unsigned char *d=out; const unsigned char *s=in;
    for(size_t i=0;i<n;i++) d[i]=s[i];
#endif
}
static void clear(void *out,size_t n) {
#ifdef EIDOLON_GUEST_NATIVE
    gu_zero_bytes(out,n);
#else
    volatile unsigned char *d=out; for(size_t i=0;i<n;i++) d[i]=0;
#endif
}
static uint64_t msr(unsigned n) {
    unsigned a,d;
    __asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(n));
    return (uint64_t)d<<32|a;
}
static void set_msr(unsigned n,uint64_t v) {
    __asm__ volatile("wrmsr"::"a"((unsigned)v),"d"((unsigned)(v>>32)),"c"(n):"memory");
}
static unsigned features(unsigned leaf,unsigned sub,unsigned reg) {
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(leaf),"c"(sub));
    return reg==0?a:reg==1?b:reg==2?c:d;
}
/* What ring 3 can see of a core's control state (replay R0, F3 and F4):
   built the same on every core from one target and read back. Counter
   reads fault (TSD) and are emulated; UMIP where the CPU has it; XSAVE
   with x87, SSE and, where present, AVX; no user FS/GS bases, PCE, PKE or
   CET; SSE on and x87 errors native; no alignment checks; NX on and fast
   system calls off. */
enum { CR0_MP=1u<<1, CR0_EM=1u<<2, CR0_TS=1u<<3, CR0_NE=1u<<5, CR0_AM=1u<<18 };
enum { CR4_TSD=1u<<2, CR4_PCE=1u<<8, CR4_OSFXSR=1u<<9, CR4_OSXMMEXCPT=1u<<10, CR4_UMIP=1u<<11,
       CR4_FSGSBASE=1u<<16, CR4_OSXSAVE=1u<<18, CR4_PKE=1u<<22, CR4_CET=1u<<23 };
#define CR0_RING3 (CR0_MP|CR0_EM|CR0_TS|CR0_NE|CR0_AM)
#define CR4_RING3 (CR4_TSD|CR4_PCE|CR4_OSFXSR|CR4_OSXMMEXCPT|CR4_UMIP|CR4_FSGSBASE|CR4_OSXSAVE|CR4_PKE|CR4_CET)
#define EFER_RING3 (UINT64_C(1)|UINT64_C(1)<<11)
/* cpuid_fault: whether ring-3 cpuid faults (replay R4.3), where the CPU
   offers it; cpuid_fault_msr and cpuid_fault_bit say how, 0 if it does not. */
typedef struct { uint64_t cr0, cr4, xcr0, efer, cpuid_fault; } machine_view;
static machine_view machine_target;
static unsigned cpuid_fault_msr;
static uint64_t cpuid_fault_bit;
/* Read by guest_enter.S: threads' vector state is in XSAVE form. */
unsigned gu_xsave_on;
static uint64_t xgetbv0(void) {
    uint32_t lo,hi;
    __asm__ volatile("xgetbv":"=a"(lo),"=d"(hi):"c"(0));
    return (uint64_t)hi<<32|lo;
}
static machine_view machine_read(void) {
    uint64_t cr0,cr4;
    __asm__ volatile("mov %%cr0,%0; mov %%cr4,%1":"=r"(cr0),"=r"(cr4));
    return (machine_view){cr0&CR0_RING3,cr4&CR4_RING3,(cr4&CR4_OSXSAVE)?xgetbv0():0,
                          msr(0xc0000080)&EFER_RING3,
                          cpuid_fault_msr?(msr(cpuid_fault_msr)&cpuid_fault_bit)!=0:0};
}
/* Apply the target on this core; 1 if the core now shows exactly it. */
static int machine_apply(const machine_view *want,machine_view *got) {
    uint64_t cr0,cr4;
    __asm__ volatile("mov %%cr0,%0; mov %%cr4,%1":"=r"(cr0),"=r"(cr4));
    cr0=(cr0&~(uint64_t)CR0_RING3)|want->cr0;
    cr4=(cr4&~(uint64_t)CR4_RING3)|want->cr4;
    __asm__ volatile("mov %0,%%cr0; mov %1,%%cr4"::"r"(cr0),"r"(cr4):"memory");
    if(want->cr4&CR4_OSXSAVE)
        __asm__ volatile("xsetbv"::"c"(0),"a"((uint32_t)want->xcr0),"d"((uint32_t)(want->xcr0>>32)):"memory");
    set_msr(0xc0000080,(msr(0xc0000080)&~EFER_RING3)|want->efer);
    if(cpuid_fault_msr)
        set_msr(cpuid_fault_msr,(msr(cpuid_fault_msr)&~cpuid_fault_bit)|(want->cpuid_fault?cpuid_fault_bit:0));
    *got=machine_read();
    return got->cr0==want->cr0 && got->cr4==want->cr4 && got->xcr0==want->xcr0 && got->efer==want->efer &&
           got->cpuid_fault==want->cpuid_fault;
}
/* Whether ring-3 cpuid can be made to fault (replay R0 reports it; R4
   decides whether to use it). AMD reports CpuidUserDis in CPUID. Intel
   reports it in MSR_PLATFORM_INFO bit 31, which exists from Nehalem on;
   under a hypervisor it is read only where the MSR is known to be
   emulated (KVM, QEMU's TCG), since an unknown MSR is a #GP in ring 0.
   KVM emulates both kinds for any guest vendor (arch/x86/kvm/msrs.c):
   MSR_PLATFORM_INFO reads with the CPUID-fault bit set and
   MSR_MISC_FEATURES_ENABLES takes it, so under KVM the Intel kind is used
   whatever the vendor when CpuidUserDis is not shown. That is what lets
   an AMD host test it (R4.3, docs/hardware-testing.md).
   0: not offered; 1: offered; 2: not known without that read. On 1,
   *how is CPUID_FAULT_MISC (MSR_MISC_FEATURES_ENABLES bit 0) or
   CPUID_FAULT_HWCR (HWCR bit 35). */
enum { CPUID_FAULT_MISC=1, CPUID_FAULT_HWCR=2 };
static unsigned vendor_is(unsigned leaf,const char *name) {
    unsigned b=features(leaf,0,1),d=features(leaf,0,3),c=features(leaf,0,2);
    const unsigned char *n=(const unsigned char *)name;
    unsigned w0=n[0]|n[1]<<8|n[2]<<16|(unsigned)n[3]<<24,w1=n[4]|n[5]<<8|n[6]<<16|(unsigned)n[7]<<24,
             w2=n[8]|n[9]<<8|n[10]<<16|(unsigned)n[11]<<24;
    return b==w0 && (leaf?c==w1:d==w1) && (leaf?d==w2:c==w2);
}
static unsigned cpuid_faulting_how(unsigned *how) {
    *how=0;
    const int kvm=((features(1,0,2)>>31)&1) && features(0x40000000,0,0)>=0x40000000 &&
                  vendor_is(0x40000000,"KVMKVMKVM\0\0\0");
    if(vendor_is(0,"AuthenticAMD") || vendor_is(0,"HygonGenuine")) {
        if(features(0x80000000,0,0)>=0x80000021 && ((features(0x80000021,0,0)>>17)&1)) {
            *how=CPUID_FAULT_HWCR;
            return 1;
        }
        if(!kvm || !((msr(0xce)>>31)&1)) return 0;
        *how=CPUID_FAULT_MISC;
        return 1;
    }
    if(!vendor_is(0,"GenuineIntel")) return 0;
    unsigned sig=features(1,0,0),family=(sig>>8)&15,model=((sig>>4)&15)|((sig>>12)&0xf0);
    if(family!=6 || model<0x1a) return 0;
    if((features(1,0,2)>>31)&1) {
        if(features(0x40000000,0,0)<0x40000000) return 2;
        if(!vendor_is(0x40000000,"KVMKVMKVM\0\0\0") && !vendor_is(0x40000000,"TCGTCGTCGTCG")) return 2;
    }
    const unsigned offered=(unsigned)(msr(0xce)>>31)&1;
    if(offered) *how=CPUID_FAULT_MISC;
    return offered;
}
__attribute__((unused)) static unsigned cpuid_faulting(void) {
    unsigned how;
    return cpuid_faulting_how(&how);
}
#ifdef EIDOLON_RT_DEMAND
static void vcpu_build_native(void);
#endif
/* Replay R4.4: boot probes. Which mediated instruction classes this CPU
   really executes, found by executing each once in ring 0 (the outcome
   does not depend on the ring for these): CPUID's feature bits say what a
   CPU advertises, not what it runs (QEMU's TCG runs rdpid whatever CPUID
   says, and runs C7 F8 as a mov). guest_enter.S resumes a probe's fault. */
uint64_t gu_probe_rip, gu_probe_resume, gu_probe_vector;
#ifdef EIDOLON_RT_DEMAND
enum { PROBE_RAN=0x100 };
#define PROBE(bytes,setup,clobber) ({ \
    uint64_t probe_out; \
    gu_probe_vector=PROBE_RAN; \
    __asm__ volatile(setup \
        "leaq 1f(%%rip),%%r11\n movq %%r11,gu_probe_rip(%%rip)\n" \
        "leaq 2f(%%rip),%%r11\n movq %%r11,gu_probe_resume(%%rip)\n" \
        "1: .byte " bytes "\n" \
        "2: movq $0,gu_probe_rip(%%rip)\n" \
        :"=a"(probe_out)::"r11","rcx","rdx","memory","cc" clobber); \
    (void)probe_out; gu_probe_vector; })
/* The classes the scan must keep: those whose instruction runs here and
   reads something that can vary (GU_SCAN_). A class whose instruction
   faults, or (xbegin) runs as a plain mov, is left to the CPU. */
__attribute__((unused)) static unsigned machine_probe_classes(uint64_t cr4) {
    unsigned scan=0;
    if(PROBE("0x0f,0xc7,0xf0","",)!=6) scan|=GU_SCAN_RDRAND;            /* rdrand %eax */
    if(PROBE("0x0f,0xc7,0xf8","",)!=6) scan|=GU_SCAN_RDSEED;            /* rdseed %eax */
    if(PROBE("0xf3,0x0f,0xc7,0xf8","",)!=6) scan|=GU_SCAN_RDSEED;       /* rdpid %rax */
    if(cr4&CR4_OSXSAVE) {
        /* xgetbv(0) reads the contract's XCR0; index 1 (XINUSE) varies. */
        if(PROBE("0x0f,0x01,0xd0","movl $1,%%ecx\n",)==PROBE_RAN) scan|=GU_SCAN_XGETBV;
    }
    {
        /* xbegin, told apart from what QEMU's TCG makes of its bytes (C7 F8
           is mov $imm32,%eax there, with the rel32 as the immediate). The
           rel32 is 128: as a mov it leaves eax 128, a value no abort status
           can take (bits 6 to 23 of a status are reserved zero). A CPU with
           RTM either starts a transaction, which leaves eax 0x5a5a5a5a and
           is committed at once by the xend, or aborts it to 3: with a
           status. A CPU without RTM #UDs at 1:. (The first version took eax
           0 for the mov, but an aborted transaction can leave 0 too: on a
           GitHub runner's Ice Lake under KVM it did, and xbegin went
           unscanned, 24 December 2026.) */
        uint64_t eax=0;
        gu_probe_vector=PROBE_RAN;
        __asm__ volatile("movl $0x5a5a5a5a,%%eax\n"
            "leaq 1f(%%rip),%%r11\n movq %%r11,gu_probe_rip(%%rip)\n"
            "leaq 4f(%%rip),%%r11\n movq %%r11,gu_probe_resume(%%rip)\n"
            /* Fixed encodings, so the fallback is exactly 128 bytes on. */
            "1: .byte 0xc7,0xf8,0x80,0,0,0\n"        /* xbegin 3f (rel32 128) */
            "2: .byte 0x3d,0x5a,0x5a,0x5a,0x5a\n"    /* cmp $0x5a5a5a5a,%%eax */
            "   .byte 0x75,121\n"                    /* jne 3f */
            "   .byte 0x0f,0x01,0xd5\n"              /* xend */
            "   .skip 118,0x90\n"
            "3:\n"
            "4: movq $0,gu_probe_rip(%%rip)\n"
            :"=a"(eax)::"r11","memory","cc");
        if(gu_probe_vector==PROBE_RAN && eax!=128) scan|=GU_SCAN_XBEGIN;
    }
    return scan;
}
#endif
/* Replay R4.4: a launch in the native CPU mode runs with CPUID faulting
   off on its core, so it reads the CPU itself; on otherwise. One MSR
   write each way per resume, only for such launches. */
__attribute__((unused)) static void cpuid_fault_set(int on) {
    if(!cpuid_fault_msr) return;
    set_msr(cpuid_fault_msr,(msr(cpuid_fault_msr)&~cpuid_fault_bit)|(on?cpuid_fault_bit:0));
}
/* Replay R4.3: the demand-paged native kernels make ring-3 cpuid fault
   where the CPU offers it, and answer it from the virtual profile
   (kernel_instruction_policy.inc). Intel: MSR_MISC_FEATURES_ENABLES bit 0;
   AMD: HWCR bit 35 (CpuidUserDis). It is set on every core from the same
   target and read back, like the rest of the contract. A build with
   EIDOLON_CPUID_TRAP_GUARD leaves it off, so the debug registers carry
   cpuid there too: that is how both ways are compared on one machine. */
static int machine_boot(void) {
    machine_view want={CR0_MP|CR0_NE,CR4_TSD|CR4_OSFXSR|CR4_OSXMMEXCPT,0,UINT64_C(1)<<11,0},got;
    unsigned how;
    const unsigned fault=cpuid_faulting_how(&how);
    if(fault==1) {
        cpuid_fault_msr=how==CPUID_FAULT_HWCR?0xc0010015u:0x140u;
        cpuid_fault_bit=how==CPUID_FAULT_HWCR?UINT64_C(1)<<35:1;
#if defined(EIDOLON_RT_DEMAND) && !defined(EIDOLON_CPUID_TRAP_GUARD)
        want.cpuid_fault=1;
#endif
    }
    if(features(0,0,0)>=7 && (features(7,0,2)&(1u<<2))) want.cr4|=CR4_UMIP;
    const unsigned ecx=features(1,0,2);
    if(ecx&(1u<<26)) {
        want.cr4|=CR4_OSXSAVE;
        want.xcr0=3|((ecx&(1u<<28))?4:0);
        if(!machine_apply(&want,&got) || features(0xd,0,1)>GU_FX_BYTES) {
            want.cr4&=~(uint64_t)CR4_OSXSAVE; want.xcr0=0; /* FXSAVE only */
        }
    }
    if(!machine_apply(&want,&got)) return 0;
    machine_target=want;
    gu_xsave_on=(want.cr4&CR4_OSXSAVE)!=0;
    serial_write("EIDOLON_MACHINE_CONTRACT cr0="); serial_hex(got.cr0);
    serial_write(" cr4="); serial_hex(got.cr4);
    serial_write(" xcr0="); serial_hex(got.xcr0);
    serial_write(" efer="); serial_hex(got.efer);
    serial_write(" cpuid_fault="); serial_write(fault==1?"1":fault==0?"0":"unknown");
    if(fault==1) serial_write(how==CPUID_FAULT_HWCR?" cpuid_fault_via=hwcr":" cpuid_fault_via=misc-features");
#ifdef EIDOLON_RT_DEMAND
    gu_rt_cpuid_faults=got.cpuid_fault!=0;
    serial_write(gu_rt_cpuid_faults?" cpuid_trap=fault":" cpuid_trap=guard");
#endif
    serial_write("\n");
#ifdef EIDOLON_RT_DEMAND
    vcpu_build_native();
#endif
    return 1;
}
static void gate(unsigned n,void (*fn)(void),unsigned dpl) {
    uint64_t addr=(uintptr_t)fn;
    idt[n]=(struct gate){(uint16_t)addr,8,0,(uint8_t)(0x8e|(dpl<<5)),(uint16_t)(addr>>16),(uint32_t)(addr>>32),0};
}
#ifndef EIDOLON_RT_DEMAND
static void map_user(uint64_t virt,const uint8_t *phys,unsigned n,uint64_t flags) {
    for(unsigned i=0;i<n;i++) pages[((virt>>12)&511)+i]=(uintptr_t)(phys+i*PAGE)|P|US|flags;
}
#endif
#ifdef EIDOLON_GUEST_LUAU
extern const uint8_t __ImageBase[];
static unsigned peek(const uint8_t *p,unsigned n) {
    unsigned v=0; for(unsigned i=0;i<n;i++) v|=(unsigned)p[i]<<(8*i);
    return v;
}
static int safe_image_range(void) {
    const uint8_t *p=__ImageBase;
    const uint64_t base=(uintptr_t)p;
    if(base>=IDENTITY_LIMIT || peek(p,2)!=0x5a4d) return 0;
    unsigned off=peek(p+60,4);
    if(off>PAGE-84 || peek(p+off,4)!=0x4550 || peek(p+off+24,2)!=0x20b) return 0;
    uint64_t size=peek(p+off+24+56,4);
    return size && size<=IDENTITY_LIMIT-base &&
        (base+size<=GU_RT_WINDOW_BASE || base>=GU_RT_WINDOW_END);
}
#endif
static int platform(void) {
#ifdef EIDOLON_GUEST_LUAU
    if(!safe_image_range()) { serial_write("EIDOLON_GUEST_IMAGE_RANGE_REFUSED\n"); return 0; }
#endif
    uintptr_t sp,cr4;
    __asm__ volatile("mov %%rsp,%0; mov %%cr4,%1":"=r"(sp),"=r"(cr4));
    if(sp>=IDENTITY_LIMIT || (uintptr_t)(trap_stack+sizeof(trap_stack))>=IDENTITY_LIMIT ||
#ifndef EIDOLON_RT_DEMAND
       (uintptr_t)(user_stack+sizeof(user_stack))>=IDENTITY_LIMIT ||
#endif
       !(cr4&(1u<<9)) || (cr4&(1u<<12)) ||
       features(0x80000000,0,0)<0x80000001 || !(features(0x80000001,0,3)&(1u<<20)) ||
       !(features(1,0,3)&(1u<<9))) return 0;
#if defined(EIDOLON_RT_DEMAND) || defined(EIDOLON_BROKER_CLIENT_LEASES)
    if(cr4&(UINT64_C(1)<<17)) return 0; /* recycle only without PCID */
#endif
    uint64_t a=msr(0x1b);
    if((a&0xC00)!=0x800 || (a&UINT64_C(0x000ffffffffff000))!=0xfee00000) return 0;
    apic=(volatile uint32_t *)(uintptr_t)0xfee00000;
    /* Drop firmware global entries; the contract does the rest. */
    cr4&=~(UINT64_C(1)<<7);
    __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
    /* Keep the fixed interrupt ABI as the only user privilege transition;
       do not inherit firmware fast syscall entry points. */
    if(!machine_boot()) return 0;
    if(features(1,0,3)&(1u<<11)) set_msr(0x174,0);
#ifndef EIDOLON_GUEST_LUAU
    size_t image=(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start;
    if(!image || image>sizeof(code)) return 0;
    bytes(code,gu_blob_start,image);
#endif
    pml4[0]=(uintptr_t)pdpt|P|RW|US;
    for(unsigned g=0;g<4;g++) {
        pdpt[g]=(uintptr_t)low[g]|P|RW;
        for(unsigned i=0;i<512;i++) low[g][i]=((uint64_t)g<<30)|((uint64_t)i<<21)|P|RW|LARGE;
    }
    pdpt[4]=(uintptr_t)up|P|RW|US;
#ifndef EIDOLON_RT_DEMAND
    up[1]=(uintptr_t)pages|P|RW|US;
#ifndef EIDOLON_GUEST_LUAU
    map_user(GU_CODE,code,(unsigned)((image+PAGE-1)/PAGE),0);
#else
    pdpt[1]|=US; /* each low identity PDE independently stays supervisor-only */
#ifndef EIDOLON_GUEST_NATIVE
    size_t personality_bytes=(uintptr_t)gu_personality_blob_end-(uintptr_t)gu_personality_blob;
    if(!personality_bytes || personality_bytes>sizeof(personality_code)) return 0;
    bytes(personality_code,gu_personality_blob,personality_bytes);
    map_user(GU_PERSONALITY_CODE,personality_code,(unsigned)((personality_bytes+PAGE-1)/PAGE),0);
    map_user(GU_PERSONALITY_EVENT,personality_event,1,RW|NX);
    map_user(GU_PERSONALITY_STACK,personality_stack,GU_PERSONALITY_STACK_BYTES/PAGE,RW|NX);
#endif
#endif
    map_user(GU_MAIL,mail,2,RW|NX);
    map_user(GU_STACK,user_stack,sizeof(user_stack)/PAGE,RW|NX);
#endif
    gdt[1]=UINT64_C(0x00af9a000000ffff); gdt[2]=UINT64_C(0x00cf92000000ffff);
    gdt[3]=UINT64_C(0x00cff2000000ffff); gdt[4]=UINT64_C(0x00affa000000ffff);
    uint64_t base=(uintptr_t)&task;
    gdt[5]=(sizeof(task)-1)|((base&0xffffff)<<16)|UINT64_C(0x0000890000000000)|((base&0xff000000)<<32);
    gdt[6]=base>>32;
    task.rsp[0]=(uintptr_t)trap_stack+sizeof(trap_stack);
    task.ist[0]=(uintptr_t)fault_stack+sizeof(fault_stack);
    task.iomap=sizeof(task);
    for(unsigned i=0;i<256;i++) gate(i,gu_default,0);
    const unsigned errors[]={8,10,11,12,17,21,29,30};
    for(unsigned i=0;i<sizeof(errors)/sizeof(*errors);i++) gate(errors[i],gu_othererr,0);
    gate(1,gu_db,0); gate(6,gu_ud,0); gate(13,gu_gp,0); gate(14,gu_pf,0);
    gate(64,gu_irq,0); gate(128,gu_sys,3); gate(255,gu_spurious,0);
    gate(IRQ_KEYBOARD,gu_irq_keyboard,0); gate(IRQ_SERIAL,gu_irq_serial,0);
    gate(IRQ_NVME,gu_irq_nvme,0); gate(IRQ_HPET,gu_irq_hpet,0);
    gate(8,gu_df,0); idt[8].ist=1;
    struct table gd={sizeof(gdt)-1,(uintptr_t)gdt},id={sizeof(idt)-1,(uintptr_t)idt};
    gu_install(&gd,&id);
    gu_boot_apic_id=features(1,0,1)>>24;
#ifdef EIDOLON_RT_DEMAND
    {
        /* R4.4: the classes this machine needs scanned: cpuid unless it
           faults, and what the boot probes find runs. The probes need this
           IDT: a probe's fault resumes through .Lkernel_fault. */
#ifdef EIDOLON_NO_BOOT_PROBES
        /* Diagnostic build (tools/kvm_diagnose.py): no probe runs, and
           every class the probes would decide is scanned. */
        const unsigned scan=(gu_rt_cpuid_faults?0:GU_SCAN_CPUID)
            |(GU_SCAN_ALL&~GU_SCAN_CPUID);
#else
        const unsigned scan=(gu_rt_cpuid_faults?0:GU_SCAN_CPUID)
            |machine_probe_classes(machine_target.cr4);
#endif
        gu_rt_scan_classes=scan;
        static const char *const names[]={"cpuid","xgetbv","rdrand","rdseed","xbegin"};
        serial_write("EIDOLON_MACHINE_SCAN scan=");
        if(!scan) serial_write("none");
        for(unsigned k=0,first=1;k<5;k++)
            if(scan&(1u<<k)) { if(!first) serial_write(","); serial_write(names[k]); first=0; }
        serial_write("\n");
    }
#endif
#ifdef EIDOLON_AP_EXEC
    gate(0xf2,ap_work_wake,0);
    gate(IRQ_AP_PREEMPT,gu_irq_ap_preempt,0);
#endif
    set_msr(0xc0000101,(uintptr_t)&boot_cpu_context);
    set_msr(0xc0000102,0);
    x86_out8(0x21,0xff); x86_out8(0xa1,0xff);
    apic[0x80/4]=0; apic[0xf0/4]=0x1ff;
    apic[0x320/4]=0x10040; apic[0x3e0/4]=3;
    return 1;
}
#ifdef EIDOLON_PKG_CODECS
enum { CODEC_RX=4, CODEC_STACK=4, CODEC_INPUT=(OC_ENCODED_MAX+PAGE-1)/PAGE,
       CODEC_OUTPUT=OC_MAX/PAGE };
extern const uint8_t gu_codec_blob[],gu_codec_blob_end[];
#if EIDOLON_PKG_TEST
static unsigned codec_spin;
#endif
#ifndef EIDOLON_RT_DEMAND
static _Alignas(PAGE) uint64_t codec_pt[512];
static _Alignas(PAGE) uint8_t codec_rx[CODEC_RX*PAGE],codec_stack[CODEC_STACK*PAGE],
    codec_in[CODEC_INPUT*PAGE],codec_out[OC_MAX];
static void codec_map(uint64_t virt,uint8_t *phys,unsigned count,uint64_t flags) {
    for(unsigned i=0;i<count;i++) codec_pt[((virt>>12)&511)+i]=(uintptr_t)(phys+i*PAGE)|P|US|flags;
}
#else
_Static_assert(OC_MAX%PAGE==0 && 1+CODEC_RX+CODEC_STACK+CODEC_INPUT+CODEC_OUTPUT==FP_NATIVE_CODEC_FRAMES,
               "codec reservation matches isolated working pages");
static unsigned codec_pages(size_t n) { return (unsigned)((n+PAGE-1)/PAGE); }
static void codec_region(fp_pool *p,fp_lease *l,uint64_t *pt,uint64_t va,unsigned count,
                         const uint8_t *src,size_t n,uint64_t flags) {
    for(unsigned i=0;i<count;i++) {
        uint8_t *page=fp_map(p,l[i]);
        if(!page) eidolon_park();
        if(n) {
            const size_t take=n>PAGE?PAGE:n;
            bytes(page,src,take); src+=take; n-=take;
        }
        pt[((va>>12)&511)+i]=(uintptr_t)page|P|US|flags;
    }
}
#endif
int gu_codec(unsigned mode,const uint8_t *encoded,size_t n,uint8_t *out,size_t want) {
    size_t rx=(uintptr_t)gu_codec_blob_end-(uintptr_t)gu_codec_blob;
    if(!rx || rx>CODEC_RX*PAGE || n>OC_ENCODED_MAX || want>OC_MAX) return OC_FORMAT;
#ifdef EIDOLON_RT_DEMAND
    fp_pool *p=frame_seed_pool();
    const unsigned code=codec_pages(rx), input=codec_pages(n), output=codec_pages(want);
    const unsigned out_start=1+code+CODEC_STACK+input, count=out_start+output;
    fp_lease l[FP_NATIVE_CODEC_FRAMES];
    uint64_t codec_owner=0;
    /* This sibling budget can admit a decode while the suspended Luau
       caller retains its entire reservation. Nothing is mapped on refusal. */
    if(!p || !fp_open_incarnation(p,FRAME_SEED_CODEC_PARENT,FP_NATIVE_CODEC_FRAMES,
                                   FP_NATIVE_CODEC_FRAMES,count,&codec_owner,l)) {
        serial_write("EIDOLON_CODEC_REFUSED backing\n");
        return OC_MEMORY;
    }
    uint64_t *codec_pt=(uint64_t *)(void *)fp_map(p,l[0]);
    if(!codec_pt) eidolon_park();
    codec_region(p,l+1,codec_pt,GU_CODE,code,gu_codec_blob,rx,0);
    codec_region(p,l+1+code,codec_pt,GU_STACK,CODEC_STACK,0,0,RW|NX);
    codec_region(p,l+1+code+CODEC_STACK,codec_pt,OC_IN,input,encoded,n,NX);
    codec_region(p,l+out_start,codec_pt,OC_OUT,output,0,0,RW|NX);
#else
    bytes(codec_rx,gu_codec_blob,rx);
    clear(codec_pt,sizeof(codec_pt)); clear(codec_stack,sizeof(codec_stack));
    clear(codec_in,sizeof(codec_in)); clear(codec_out,sizeof(codec_out));
    bytes(codec_in,encoded,n);
    codec_map(GU_CODE,codec_rx,(unsigned)((rx+PAGE-1)/PAGE),0);
    codec_map(GU_STACK,codec_stack,CODEC_STACK,RW|NX);
    codec_map(OC_IN,codec_in,(unsigned)((n+PAGE-1)/PAGE),NX);
    codec_map(OC_OUT,codec_out,(unsigned)((want+PAGE-1)/PAGE),RW|NX);
#endif

    /* Use the resident codec/broker tables, not a native caller's private
       CR3. On compatibility builds, hide the shared low user subtree. */
    uint64_t caller_low=pdpt[1],caller_high=up[1];
    pdpt[1]&=~(uint64_t)US; /* includes native image and arenas */
    up[1]=(uintptr_t)codec_pt|P|RW|US;
    gu_thread job;
    clear(&job,sizeof(job));
    job.fx[0]=0x7f; job.fx[1]=3; job.fx[24]=0x80; job.fx[25]=0x1f;
    job.regs.rip=GU_CODE; job.regs.rsp=GU_STACK_END-8;
    job.regs.cs=0x23; job.regs.ss=0x1b; job.regs.flags=0x202;
    job.regs.rdi=mode; job.regs.rsi=n; job.regs.rdx=want;
#if EIDOLON_PKG_TEST
    job.regs.rcx=codec_spin; codec_spin=0;
#endif
    unsigned ticks=8000000;
    int rc=OC_TRAP;
    const unsigned before=timer_pending_bits();
    unsigned stale=0;
    apic[0x320/4]=64;
    for(;;) {
        const unsigned armed=ticks;
        apic[0x380/4]=ticks;
        const unsigned armed_read=apic[0x390/4];
        gu_resume(&job,(uintptr_t)pml4);
        ticks=apic[0x390/4]; apic[0x380/4]=0;
        if(job.regs.vec==64) {
            apic[0xb0/4]=0;
            if(stale<TIMER_STALE_MAX && timer_stale("codec",ticks,armed,armed_read,before)) {
                ++stale;
                continue;
            }
            rc=OC_TIMER;
            break;
        }
        const int interrupted=gk_irq_exit(job.regs.vec); /* always EOI */
        if(!ticks || interrupted) {
            if(!ticks) ticks=1;
            continue;
        }
        if(job.regs.vec==128 && job.regs.rax==OC_FINISH)
            rc=job.regs.rdx==UINT64_MAX?OC_FORMAT:job.regs.rdx!=want?OC_LENGTH:OC_OK;
        break;
    }
    pdpt[1]=caller_low; up[1]=caller_high;
    /* An invalid result cannot leave a prefix in the caller's buffer. */
#ifdef EIDOLON_RT_DEMAND
    if(rc==OC_OK) for(unsigned i=0;want;i++) {
        const size_t take=want>PAGE?PAGE:want;
        bytes(out,fp_physical(p,l[out_start+i].index),take);
        out+=take; want-=take;
    }
    /* Restoring host CR3 flushed guest translations and the supervisor
       root no longer references this codec leaf. Reclaim on every exit. */
    clear(codec_pt,PAGE);
    __asm__ volatile("":::"memory");
    for(unsigned i=0;i<count;i++)
        if(!fp_unmapped(p,l[i]) || !fp_retire(p,l[i])) eidolon_park();
    if(!fp_scrub_many(p,codec_owner,l,count) || !fp_close_budget(p,codec_owner) ||
       !fp_drop_incarnation(p,codec_owner)) eidolon_park();
#else
    if(rc==OC_OK) bytes(out,codec_out,want);
#endif
    if(rc==OC_TIMER) serial_write("EIDOLON_CODEC_REVOKED timer\n");
    else if(rc==OC_LENGTH) serial_write("EIDOLON_CODEC_REJECTED length\n");
    else if(rc==OC_TRAP) serial_write("EIDOLON_CODEC_REVOKED trap\n");
    return rc;
}
#endif
#ifndef EIDOLON_BROKER
static int console_echo=1;
#endif
