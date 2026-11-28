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

/* Windows x64 kernel call with RCX = supervisor address of frame. */
.globl gu_resume
gu_resume:
    pushq %rbp
    pushq %rbx
    pushq %rsi
    pushq %rdi
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp,gu_saved_rsp(%rip)
    movq %cr3,%rax
    movq %rax,gu_old_cr3(%rip)
    fxsave64 gu_kernel_fx(%rip)
    fxrstor64 gu_user_fx(%rip)
#ifdef EIDOLON_GUEST_LUAU
    movq %rcx,%r10
    movl $0xc0000100,%ecx
    rdmsr
    shlq $32,%rdx
    orq %rdx,%rax
    movq %rax,gu_kernel_fs(%rip)
    movq gu_user_fs(%rip),%rax
    movq %rax,%rdx
    shrq $32,%rdx
    wrmsr
    movq %r10,%rcx
#endif
    movq gu_new_cr3(%rip),%rax
    movq %rax,%cr3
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
NOERR gu_sys, 128
NOERR gu_spurious, 255
NOERR gu_default, 254
NOERR gu_ud, 6
ERR gu_gp, 13
ERR gu_pf, 14
ERR gu_othererr, 253

.Lcommon:
    cli
    cld
    /* A kernel-mode trap is not a worker exit. Fail closed. */
    testb $3,24(%rsp)
    jz .Lkernel_fault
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
    leaq gu_process(%rip),%rdi
    movl $22,%ecx
    rep movsq
    fxsave64 gu_user_fx(%rip)
    fxrstor64 gu_kernel_fx(%rip)
#ifdef EIDOLON_GUEST_LUAU
    movl $0xc0000100,%ecx
    movq gu_kernel_fs(%rip),%rax
    movq %rax,%rdx
    shrq $32,%rdx
    wrmsr
#endif
    movq gu_old_cr3(%rip),%rax
    movq %rax,%cr3
    pushq $2
    popfq
    movq gu_saved_rsp(%rip),%rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rdi
    popq %rsi
    popq %rbx
    popq %rbp
    retq
.Lkernel_fault:
    hlt
    jmp .Lkernel_fault
