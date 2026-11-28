/* x86-64 SysV, single sandbox / thread. No signal-mask state or TLS. */
.text
.globl en_setjmp
.type en_setjmp,@function
en_setjmp:
    movq %rbx,0(%rdi)
    movq %rbp,8(%rdi)
    movq %r12,16(%rdi)
    movq %r13,24(%rdi)
    movq %r14,32(%rdi)
    movq %r15,40(%rdi)
    leaq 8(%rsp),%rdx
    movq %rdx,48(%rdi)
    movq (%rsp),%rdx
    movq %rdx,56(%rdi)
    stmxcsr 64(%rdi)
    fnstcw 68(%rdi)
    xorl %eax,%eax
    ret
.size en_setjmp,.-en_setjmp

.globl en_longjmp
.type en_longjmp,@function
en_longjmp:
    movl %esi,%eax
    testl %eax,%eax
    jne 1f
    incl %eax
1:
    ldmxcsr 64(%rdi)
    fldcw 68(%rdi)
    movq 0(%rdi),%rbx
    movq 8(%rdi),%rbp
    movq 16(%rdi),%r12
    movq 24(%rdi),%r13
    movq 32(%rdi),%r14
    movq 40(%rdi),%r15
    movq 48(%rdi),%rsp
    jmp *56(%rdi)
.size en_longjmp,.-en_longjmp
.section .note.GNU-stack,"",@progbits
