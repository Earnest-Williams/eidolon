/*
 * After successful ExitBootServices, abandon the firmware stack, clear IF and
 * DF, then enter the kernel using the Windows x64 C ABI (RCX = handoff).
 * The firmware's initial mappings remain in place for milestone 1.
 */
.text
.globl eidolon_enter_kernel
.p2align 4
eidolon_enter_kernel:
    cli
    cld
    leaq eidolon_stack_top(%rip), %rsp
    andq $-16, %rsp
    subq $32, %rsp
    callq eidolon_kernel_main

.globl eidolon_park
.p2align 4
eidolon_park:
    cli
1:
    hlt
    jmp 1b

.bss
.p2align 4
eidolon_stack:
    .space 32768
eidolon_stack_top:
