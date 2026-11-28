.text
.globl probe_enter_native
.p2align 4
probe_enter_native:
    cli
    cld
    leaq probe_stack_end(%rip), %rsp
    andq $-16, %rsp
    subq $32, %rsp
    callq probe_native_main
    ud2
.bss
.p2align 4
probe_stack:
    .space 32768
probe_stack_end:
