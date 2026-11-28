.syntax unified
.cpu cortex-a8
.arm

.section .boot,"ax",%progbits
.align 5
.global am3358_start
am3358_start:
    b start
    b fault
    b fault
    b fault
    b fault
    b fault
    b fault
    b fault

start:
    /* ROM transfers control in ARM state; no stack accesses before this. */
    cpsid if, #0x13
    ldr sp, =__stack_top
    /* Use our vectors rather than the ROM's. Leave other control bits alone. */
    ldr r0, =am3358_start
    mcr p15, 0, r0, c12, c0, 0
    mrc p15, 0, r0, c1, c0, 0
    bic r0, r0, #(1 << 13)
    mcr p15, 0, r0, c1, c0, 0
    isb

    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    bl am3358_main

fault:
    cpsid if
2:  wfi
    b 2b
    .ltorg
