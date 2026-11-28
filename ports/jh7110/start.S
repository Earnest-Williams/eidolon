/* Supervisor-mode RISC-V flat Image entry. U-Boot supplies hart ID and FDT. */
.section .text.boot,"ax",@progbits
.option push
.option norvc
.option norelax
.balign 8
.global _start
.type _start,@function
_start:
    j .Lentry
    nop
    .dword 0x200000
    .dword __image_size
    .dword 0
    .word 2
    .word 0
    .dword 0
    .dword 0x5643534952
    .word 0x05435352
    .word 0
.Lentry:
    csrci sstatus, 2
    csrw sie, zero
    la t0, .Lpark
    csrw stvec, t0
    la sp, __stack_top
    la t0, __bss_start
    la t1, __bss_end
1:  bgeu t0, t1, 2f
    sd zero, 0(t0)
    addi t0, t0, 8
    j 1b
2:  call jh7110_main
    j .Lpark
.balign 4
.Lpark:
    wfi
    j .Lpark
.size _start, . - _start
.option pop
