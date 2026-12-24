/* Replay R4's guard fixtures: each instruction that reads the machine in
   a function of its own, so the scan finds exactly the starts listed.
   GUARD_SET selects one image: 1 cpuid, 2 xgetbv, rdrand and rdseed, 3 xbegin
   and rdpid, 4 five cpuids (over the guard's four), 5 none (clean), 6 five
   rdrands (over the guard's four whether or not cpuid faults), 7 page
   stepping (R4.4: laid out by page, below). No alignment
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
#if GUARD_SET == 7
/* Replay R4.4's stepping fixture, laid out by page in .text.step:

   page E (clean): step_pushf_clean, then at E+4090 step_straddle, a
       10-byte movabs that ends in page C;
   page C (stepped): the instructions stepping must handle, a cpuid in
       step_cpuid, an rdrand that is never run (so the page is stepped
       where cpuid faults too), and at C+4095 the first byte of a cpuid
       that ends on page D;
   page D (stepped): that cpuid's second byte, and another rdrand never run.

   Every function that runs cpuid saves rbx. */
.section .text.step,"ax",@progbits
.balign 4096
step_page_e:
/* uint64_t step_pushf_clean(void): flags after xor and stc, natively. */
.globl step_pushf_clean
step_pushf_clean:
    xorl %eax,%eax
    stc
    pushfq
    popq %rax
    ret
    .fill step_page_e+4090-., 1, 0xcc
/* uint64_t step_straddle(void): begins on page E and ends on page C. */
.globl step_straddle
step_straddle:
    movabsq $0x1122334455667788,%rax
    ret
/* uint64_t step_pushf(void): the same, on a stepped page. */
.globl step_pushf
step_pushf:
    xorl %eax,%eax
    stc
    pushfq
    popq %rax
    ret
/* uint64_t step_popf(uint64_t flags): popf, then the flags pushf sees. */
.globl step_popf
step_popf:
    pushq %rdi
    popfq
    pushfq
    popq %rax
    ret
/* uint32_t step_cpuid(uint32_t leaf): ebx of cpuid(leaf). */
.globl step_cpuid
step_cpuid:
    pushq %rbx
    movl %edi,%eax
    xorl %ecx,%ecx
    cpuid
    movl %ebx,%eax
    popq %rbx
    ret
/* uint32_t step_iret(void): iretq to the next instruction, then ebx of
   cpuid(0): still mediated after the return. */
.globl step_iret
step_iret:
    pushq %rbx
    movq %rsp,%rax
    movl %ss,%ecx
    pushq %rcx
    pushq %rax
    pushfq
    movl %cs,%ecx
    pushq %rcx
    leaq 1f(%rip),%rcx
    pushq %rcx
    iretq
1:  xorl %eax,%eax
    xorl %ecx,%ecx
    cpuid
    movl %ebx,%eax
    popq %rbx
    ret
/* void step_movss_cpuid(void): cpuid in the shadow of a load of SS from
   memory, which stepping does not emulate. */
.globl step_movss_cpuid
step_movss_cpuid:
    pushq %rbx
    movl %ss,%eax
    pushq %rax
    movw (%rsp),%ss
    cpuid
    popq %rax
    popq %rbx
    ret
/* uint32_t step_movss_reg(void): the same from a register, which stepping
   emulates: ebx of cpuid(0), answered. */
.globl step_movss_reg
step_movss_reg:
    pushq %rbx
    movl %ss,%r9d
    xorl %eax,%eax
    xorl %ecx,%ecx
    movl %r9d,%ss
    cpuid
    movl %ebx,%eax
    popq %rbx
    ret
/* void step_movss_nop(void): the same load of SS, with nothing after. */
.globl step_movss_nop
step_movss_nop:
    movl %ss,%eax
    movl %eax,%ss
    nop
    ret
/* void step_tf(void): the program sets TF itself. */
.globl step_tf
step_tf:
    pushfq
    orq $0x100,(%rsp)
    popfq
    nop
    nop
    ret
/* void step_iret_null_ss(void): iretq to ring 3 with a null SS, which the
   CPU refuses (#GP). Stepping does not emulate a return it cannot show is
   ordinary, so the recording is invalidated (iret-form) and the CPU's
   fault ends the program. */
.globl step_iret_null_ss
step_iret_null_ss:
    movq %rsp,%rax
    pushq $0
    pushq %rax
    pushfq
    movl %cs,%ecx
    pushq %rcx
    leaq 1f(%rip),%rcx
    pushq %rcx
    iretq
1:  ret
/* uint64_t step_pushf_straddle(void): pushfq whose 8 bytes straddle a
   page boundary of the stack. Stepping cannot write the image in one piece
   and runs it natively, so the CPU pushes TF too (emulation-fallback). */
.globl step_pushf_straddle
step_pushf_straddle:
    movq %rsp,%r10
    leaq -64(%rsp),%rax
    andq $-4096,%rax
    movq $0,-8(%rax)            /* fault in the page below */
    leaq 4(%rax),%rsp
    pushfq
    popq %rax
    movq %r10,%rsp
    ret
/* void step_int1(void): the program's own debug exception (int1, F1) on
   a stepped page. Its #DB is not the step's, though DR6.BS is clear on
   it as on a step trap whose BS a hypervisor lost; it ends the program. */
.globl step_int1
step_int1:
    .byte 0xf1
    ret
/* Never run: keep page C stepped, and the image overflow, where cpuid
   faults. */
step_never_c:
    rdrand %eax
    ret
    rdrand %eax
    ret
    rdrand %eax
    ret
    rdrand %eax
    ret
/* uint32_t step_split(void): ebx of cpuid(0), the cpuid across C and D. */
.globl step_split
step_split:
    pushq %rbx
    xorl %eax,%eax
    xorl %ecx,%ecx
    jmp step_split_at
    .fill step_page_e+8191-., 1, 0xcc
step_split_at:
    .byte 0x0f
    .byte 0xa2
    movl %ebx,%eax
    popq %rbx
    ret
step_never_d:
    rdrand %eax
    ret
.text
#endif

