.section .text.boot,"ax"
.global _start
_start:
    b boot
    .long 0
    .quad 0x80000
    .quad __image_size
    .quad 0xa
    .quad 0,0,0
    .long 0x644d5241
    .long 0
boot:
    msr daifset,#15
    mov x19,x0
    ldr x1,=__stack_end
    mov sp,x1
    ldr x1,=__bss_start
    ldr x2,=__bss_end
1:  cmp x1,x2
    b.hs 2f
    stp xzr,xzr,[x1],#16
    b 1b
2:  mov x0,x19
    bl armvirt_main
3:  wfe
    b 3b

.section .text,"ax"
.global memset
.type memset,%function
memset:
    mov x3,x0
    cbz x2, 2f
1:  strb w1,[x3],#1
    subs x2,x2,#1
    b.ne 1b
2:  ret
.size memset,.-memset

.global memcpy
.type memcpy,%function
memcpy:
    mov x3,x0
    cbz x2,2f
1:  ldrb w4,[x1],#1
    strb w4,[x3],#1
    subs x2,x2,#1
    b.ne 1b
2:  ret
.size memcpy,.-memcpy
