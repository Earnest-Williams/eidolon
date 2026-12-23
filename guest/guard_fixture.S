/* Replay R4's guard fixtures: each instruction that reads the machine in
   a function of its own, so the scan finds exactly the starts listed.
   GUARD_SET selects one image: 1 cpuid, 2 xgetbv, rdrand and rdseed, 3 xbegin
   and rdpid, 4 five cpuids (over the guard's four), 5 none (clean), 6 five
   rdrands (over the guard's four whether or not cpuid faults). No alignment
   padding: a byte before a candidate is the previous function's ret. */
.text
#if GUARD_SET == 1 || GUARD_SET == 4
/* void guard_cpuid(uint32_t leaf, uint32_t out[4]) */
.globl guard_cpuid
guard_cpuid:
    pushq %rbx
    movq %rsi,%r8
    movl %edi,%eax
    xorl %ecx,%ecx
    cpuid
    movl %eax,0(%r8)
    movl %ebx,4(%r8)
    movl %ecx,8(%r8)
    movl %edx,12(%r8)
    popq %rbx
    ret
#endif
#if GUARD_SET == 1
/* guard_hidden: mov $0x00c3a20f,%eax; ret. One byte in, the immediate
   is cpuid; ret: a cpuid start that only a jump reaches. */
.globl guard_hidden
guard_hidden:
    .byte 0xb8,0x0f,0xa2,0xc3,0x00
    ret
/* uint32_t guard_hidden_mov(void): runs the mov. */
.globl guard_hidden_mov
guard_hidden_mov:
    jmp guard_hidden
/* void guard_hidden_jump(uint32_t out[4]): runs the hidden cpuid, leaf 0. */
.globl guard_hidden_jump
guard_hidden_jump:
    pushq %rbx
    movq %rdi,%r8
    xorl %eax,%eax
    xorl %ecx,%ecx
    call guard_hidden+1
    movl %eax,0(%r8)
    movl %ebx,4(%r8)
    movl %ecx,8(%r8)
    movl %edx,12(%r8)
    popq %rbx
    ret
/* void guard_rf_escape(uint32_t out[4]): cpuid leaf 1 right after a
   ring-3 iretq that sets RF, which suppresses an instruction breakpoint
   for one instruction. */
.globl guard_rf_escape
guard_rf_escape:
    pushq %rbx
    movq %rdi,%r8
    movl $1,%eax
    xorl %ecx,%ecx
    movq %rsp,%r10
    movl %ss,%r9d
    pushq %r9
    pushq %r10
    pushfq
    orq $0x10000,(%rsp)
    movl %cs,%r9d
    pushq %r9
    leaq 1f(%rip),%r9
    pushq %r9
    iretq
1:  cpuid
    movl %eax,0(%r8)
    movl %ebx,4(%r8)
    movl %ecx,8(%r8)
    movl %edx,12(%r8)
    popq %rbx
    ret
/* void guard_ss_escape(uint32_t out[4]): cpuid leaf 1 right after a load
   of SS, which may hold off a debug exception for one instruction. */
.globl guard_ss_escape
guard_ss_escape:
    pushq %rbx
    movq %rdi,%r8
    movl $1,%eax
    xorl %ecx,%ecx
    movl %ss,%r9d
    movl %r9d,%ss
    cpuid
    movl %eax,0(%r8)
    movl %ebx,4(%r8)
    movl %ecx,8(%r8)
    movl %edx,12(%r8)
    popq %rbx
    ret
#endif
#if GUARD_SET == 2
/* uint64_t guard_xgetbv(uint32_t index) */
.globl guard_xgetbv
guard_xgetbv:
    movl %edi,%ecx
    xgetbv
    shlq $32,%rdx
    orq %rdx,%rax
    ret
.globl guard_rdrand
guard_rdrand:
    rdrand %eax
    ret
.globl guard_rdseed
guard_rdseed:
    rdseed %eax
    ret
#endif
#if GUARD_SET == 3
.globl guard_xbegin
guard_xbegin:
    xbegin 1f
    xend
1:  ret
.globl guard_rdpid
guard_rdpid:
    rdpid %rax
    ret
#endif
#if GUARD_SET == 4
.globl guard_more
guard_more:
    cpuid
    ret
    cpuid
    ret
    cpuid
    ret
    cpuid
    ret
#endif
#if GUARD_SET == 6
/* uint32_t guard_rdrand(void), then four more starts. */
.globl guard_rdrand
guard_rdrand:
    rdrand %eax
    ret
    rdrand %eax
    ret
    rdrand %eax
    ret
    rdrand %eax
    ret
    rdrand %eax
    ret
#endif
