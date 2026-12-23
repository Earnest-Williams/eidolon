.text
.globl gu_install
gu_install:
    lgdt (%rcx)
    lidt (%rdx)
    pushq $8
    leaq .Lcs(%rip), %rax
    pushq %rax
    lretq
.Lcs:
    movw $16,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%ss
    movw $40,%ax
    ltr %ax
    retq

/* Windows x64: RCX = thread context, RDX = worker CR3. */
.globl gu_resume
gu_resume:
    movq %rdx,%r11
    pushq %rbp
    pushq %rbx
    pushq %rsi
    pushq %rdi
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rcx,%gs:0
    movq %rsp,%gs:8
    movq %cr3,%rax
    movq %rax,%gs:16
    fxsave64 %gs:32
    /* The thread's vector state: XSAVE form when the core enables it. */
    cmpl $0,gu_xsave_on(%rip)
    je 1f
    movl $-1,%eax
    movl $-1,%edx
    xrstor64 192(%rcx)
    jmp 2f
1:  fxrstor64 192(%rcx)
2:
    /* Its data-segment selectors (replay F2). Loading FS clears its base,
       so the thread's base is written after; GS is loaded after swapgs. */
    movw 1032(%rcx),%ds
    movw 1034(%rcx),%es
#ifdef EIDOLON_GUEST_LUAU
    movq %rcx,%r10
    movl $0xc0000100,%ecx
    rdmsr
    shlq $32,%rdx
    orq %rdx,%rax
    movq %rax,%gs:24
    movw 1036(%r10),%fs
    movq 1024(%r10),%rax
    movq %rax,%rdx
    shrq $32,%rdx
    wrmsr
    movq %r10,%rcx
#else
    movw 1036(%rcx),%fs
#endif
    movzwl 1038(%rcx),%eax
    movq %rax,120(%rcx)         /* the vector slot, popped past below */
    movq %r11,%cr3
    movq %rcx,%rsp
    popq %rax
    popq %rbx
    popq %rcx
    popq %rdx
    popq %rbp
    popq %rsi
    popq %rdi
    popq %r8
    popq %r9
    popq %r10
    popq %r11
    popq %r12
    popq %r13
    popq %r14
    popq %r15
    addq $16,%rsp
    swapgs
    movw -16(%rsp),%gs
    lfence
    iretq

.macro NOERR name, vec
.globl \name
\name:
    pushq $0
    pushq $\vec
    jmp .Lcommon
.endm
.macro ERR name, vec
.globl \name
\name:
    pushq $\vec
    jmp .Lcommon
.endm
NOERR gu_irq, 64
NOERR gu_irq_keyboard, 65
NOERR gu_irq_serial, 66
NOERR gu_irq_nvme, 67
NOERR gu_irq_hpet, 68
#ifdef EIDOLON_AP_EXEC
NOERR gu_irq_ap_preempt, 243
#endif
NOERR gu_sys, 128
NOERR gu_spurious, 255
NOERR gu_default, 254
NOERR gu_ud, 6
NOERR gu_db, 1
ERR gu_gp, 13
ERR gu_pf, 14
ERR gu_othererr, 253
ERR gu_df, 8

.Lcommon:
    cli
    cld
    /* A kernel-mode trap is not a worker exit. Device interrupts in kernel
       mode only wake an idle HLT; anything else fails closed. */
    testb $3,24(%rsp)
    jz .Lkernel_trap
    swapgs
    lfence
    pushq %r15
    pushq %r14
    pushq %r13
    pushq %r12
    pushq %r11
    pushq %r10
    pushq %r9
    pushq %r8
    pushq %rdi
    pushq %rsi
    pushq %rbp
    pushq %rdx
    pushq %rcx
    pushq %rbx
    pushq %rax
    movq %rsp,%rsi
    movq %gs:0,%rdi
    movq %rdi,%r8
    movl $22,%ecx
    rep movsq
    movw %ds,1032(%r8)
    movw %es,1034(%r8)
    movw %fs,1036(%r8)
    movw %gs,1038(%r8)
    cmpl $0,gu_xsave_on(%rip)
    je 1f
    movl $-1,%eax
    movl $-1,%edx
    xsave64 192(%r8)
    jmp 2f
1:  fxsave64 192(%r8)
2:  fxrstor64 %gs:32
#ifdef EIDOLON_GUEST_LUAU
    movl $0xc0000100,%ecx
    rdmsr
    shlq $32,%rdx
    orq %rdx,%rax
    movq %rax,1024(%r8)
    movq %gs:24,%rax
    movq %rax,%rdx
    shrq $32,%rdx
    wrmsr
#endif
    movq %gs:16,%rax
    movq %rax,%cr3
    pushq $2
    popfq
    movq $0,%gs:0
    movq %gs:8,%rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rdi
    popq %rsi
    popq %rbx
    popq %rbp
    retq
.Lkernel_trap:
#ifdef EIDOLON_AP_EXEC
    cmpq $243,(%rsp)
    je .Lkernel_eoi
#endif
    cmpq $255,(%rsp)
    je .Lkernel_return          /* spurious: no EOI */
    cmpq $64,(%rsp)
    jb .Lkernel_fault
    cmpq $68,(%rsp)
    ja .Lkernel_fault
    pushq %rax
    pushq %rcx
    movq 16(%rsp),%rcx          /* count kernel-mode wakes per vector */
    leaq gu_irq_counts(%rip),%rax
    incq -512(%rax,%rcx,8)
    movabsq $0xfee000b0,%rax    /* local APIC EOI */
    movl $0,(%rax)
    popq %rcx
    popq %rax
    jmp .Lkernel_return
#ifdef EIDOLON_AP_EXEC
.Lkernel_eoi:
    pushq %rax
    movabsq $0xfee000b0,%rax
    movl $0,(%rax)
    popq %rax
#endif
.Lkernel_return:
    addq $16,%rsp
    iretq
.Lkernel_fault:
    /* A boot probe (replay R4.4, kernel_platform.inc): a fault at the rip
       in gu_probe_rip resumes at gu_probe_resume with its vector in
       gu_probe_vector. Anything else is a real kernel fault. */
    pushq %rax
    movq gu_probe_rip(%rip),%rax
    testq %rax,%rax
    jz 1f
    cmpq %rax,24(%rsp)
    jne 1f
    movq 8(%rsp),%rax
    movq %rax,gu_probe_vector(%rip)
    movq gu_probe_resume(%rip),%rax
    movq %rax,24(%rsp)
    movq $0,gu_probe_rip(%rip)
    popq %rax
    jmp .Lkernel_return
1:  popq %rax
    /* A kernel fault: save the same frame a worker exit records, move to
       a stack of its own and write a crash dump. gu_crash never returns. */
    pushq %r15
    pushq %r14
    pushq %r13
    pushq %r12
    pushq %r11
    pushq %r10
    pushq %r9
    pushq %r8
    pushq %rdi
    pushq %rsi
    pushq %rbp
    pushq %rdx
    pushq %rcx
    pushq %rbx
    pushq %rax
    movl $1,%eax
    xorl %ecx,%ecx
    cpuid
    shrl $24,%ebx
    cmpl gu_boot_apic_id(%rip),%ebx
    jne .Lkernel_halt
    movq %rsp,%rcx
    leaq gu_crash_stack_top(%rip),%rsp
    movq (%rsp),%rsp
    andq $-16,%rsp
    subq $32,%rsp
    call gu_crash
.Lkernel_halt:
    cli
    hlt
    jmp .Lkernel_halt
