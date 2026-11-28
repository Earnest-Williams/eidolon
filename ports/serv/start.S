/* SERV has no usable CSRs or WFI in this plain RV32I configuration. */
.section .text.serv_start,"ax",@progbits
.option push
.option norelax
.balign 4
.global _start
.type _start,@function
_start:
    la sp, __stack_top
    la t0, __bss_start
    la t1, __bss_end
1:  bgeu t0, t1, 2f
    sw zero, 0(t0)
    addi t0, t0, 4
    j 1b
2:  call serv_kernel_main
3:  j 3b
.size _start, . - _start
.option pop
