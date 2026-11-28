/* Common machine-mode entry for RV32 microcontrollers. */
.section .text.rv32_start,"ax",@progbits
.option push
.option norvc
.option norelax
.balign 4
.global _start
.type _start,@function
_start:
    csrci mstatus, 8
    csrw mie, zero
    la sp, __stack_top
    la t0, .Lpark
    csrw mtvec, t0
    la t0, __bss_start
    la t1, __bss_end
1:  bgeu t0, t1, 2f
    sw zero, 0(t0)
    addi t0, t0, 4
    j 1b
2:  call rv32_kernel_main
    j .Lpark
.size _start, . - _start

/* Keep direct-mode trap address aligned for cores with larger MTVEC WARL alignment. */
.balign 256
.Lpark:
    wfi
    j .Lpark
.option pop

.section .text.rv32_mul,"ax",@progbits
.global rv32_mul
.type rv32_mul,@function
rv32_mul:
.option push
.option arch, +m
    mul a0, a0, a1
    ret
.option pop
.size rv32_mul, . - rv32_mul

.section .text.rv32_soft_mul,"ax",@progbits
.global rv32_soft_mul
.type rv32_soft_mul,@function
rv32_soft_mul:
    li a2, 0
    li a3, 32
1:  andi a4, a1, 1
    beqz a4, 2f
    add a2, a2, a0
2:  slli a0, a0, 1
    srli a1, a1, 1
    addi a3, a3, -1
    bnez a3, 1b
    mv a0, a2
    ret
.size rv32_soft_mul, . - rv32_soft_mul
