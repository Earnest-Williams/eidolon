.syntax unified
.cpu arm7tdmi
.arm

.section .cart,"ax",%progbits
.global agb_cart
agb_cart:
    b agb_start
    .space 188  /* packer supplies the fixed GBA cartridge fields */

.section .text.agb_start,"ax",%progbits
.arm
.global agb_start
agb_start:
    msr cpsr_c, #0xdf             /* system mode, ARM, IRQ and FIQ masked */
    ldr sp, =__stack_top
    ldr r0, =0x04000208           /* IME */
    mov r2, #0
    strh r2, [r0]
    ldr r0, =__bss_start
    ldr r1, =__bss_end
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    bl agb_main
2:  b 2b
    .ltorg

.section .text.agb_interwork,"ax",%progbits
.arm
.global agb_interwork
.type agb_interwork,%function
agb_interwork:
    ldr r2, =thumb_mix
    bx r2                         /* tail call into Thumb, keep ARM return address */
    .ltorg
.thumb
.thumb_func
thumb_mix:
    adds r0, r0, r1
    movs r1, #0x5a
    eors r0, r1
    bx lr
