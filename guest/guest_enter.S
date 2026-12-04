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
    fxrstor64 176(%rcx)
#ifdef EIDOLON_GUEST_LUAU
    movq %rcx,%r10
    movl $0xc0000100,%ecx
    rdmsr
    shlq $32,%rdx
    orq %rdx,%rax
    movq %rax,%gs:24
    movq 688(%r10),%rax
    movq %rax,%rdx
    shrq $32,%rdx
    wrmsr
    movq %r10,%rcx
#endif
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
    fxsave64 176(%r8)
    fxrstor64 %gs:32
#ifdef EIDOLON_GUEST_LUAU
    movl $0xc0000100,%ecx
    rdmsr
    shlq $32,%rdx
    orq %rdx,%rax
    movq %rax,688(%r8)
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
