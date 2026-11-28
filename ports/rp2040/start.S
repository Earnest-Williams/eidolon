.syntax unified
.cpu cortex-m0plus
.thumb

/* RP2040 ROM RAM boot jumps to the lowest UF2 target, not a vector table. */
.section .boot,"ax",%progbits
.global rp2040_start
.thumb_func
rp2040_start:
    cpsid i
    ldr r0, =__stack_top
    mov sp, r0
    /* The ROM may leave VTOR pointing at its own vectors. */
    ldr r0, =0xe000ed08
    ldr r1, =rp2040_vectors
    str r1, [r0]
    dsb
    isb

    ldr r0, =__bss_start
    ldr r1, =__bss_end
    movs r2, #0
1:  cmp r0, r1
    bhs 2f
    str r2, [r0]
    adds r0, #4
    b 1b
2:  bl rp2040_main

.thumb_func
rp2040_fault:
    cpsid i
3:  wfi
    b 3b
    .ltorg

.section .vectors,"a",%progbits
.global rp2040_vectors
rp2040_vectors:
    .word __stack_top
    .word rp2040_start
    .rept 46
    .word rp2040_fault
    .endr
