.text
.code16
.globl ap_blob_start
ap_blob_start:
    cli
    cld
    movw %cs,%ax
    movw %ax,%ds
    movzwl %ax,%ebx
    shll $4,%ebx
    lgdtl (ap_gdtr-ap_blob_start)
    movl %cr0,%eax
    orl $1,%eax
    movl %eax,%cr0
    .byte 0x66,0xea
.globl ap_pm_jump
ap_pm_jump:
    .long 0
    .word 8

.code32
.globl ap_pm
ap_pm:
    movw $16,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%ss
    movl %cr4,%eax
    andl $0xfffcff7f,%eax
    orl $0x620,%eax
    movl %eax,%cr4
    movl (ap_cr3-ap_blob_start)(%ebx),%eax
    movl %eax,%cr3
    movl $0xc0000080,%ecx
    rdmsr
    orl $0x900,%eax
    wrmsr
    movl %cr0,%eax
    andl $0x9ffffff3,%eax
    orl $0x80010023,%eax
    movl %eax,%cr0
    .byte 0xea
.globl ap_lm_jump
ap_lm_jump:
    .long 0
    .word 24

.code64
.globl ap_lm
ap_lm:
    movq ap_sp(%rip),%rsp
    andq $-16,%rsp
    subq $32,%rsp
    movq ap_arg(%rip),%rcx
    callq *ap_entry(%rip)
1:  cli
    hlt
    jmp 1b

.p2align 3
.globl ap_gdt
ap_gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
    .quad 0x00af9a000000ffff
ap_gdtr:
    .word 31
.globl ap_gdtr_base
ap_gdtr_base:
    .long 0
.globl ap_cr3
ap_cr3:
    .long 0
.globl ap_sp,ap_arg,ap_entry
ap_sp:
    .quad 0
ap_arg:
    .quad 0
ap_entry:
    .quad 0
.globl ap_blob_end
ap_blob_end:

.globl ap_set_descriptors
ap_set_descriptors:
    lgdt (%rcx)
    lidt (%rdx)
    pushq $8
    leaq 2f(%rip),%rax
    pushq %rax
    lretq
2:  movw $16,%ax
    movw %ax,%ds
    movw %ax,%ss
    movw %ax,%es
    movw $40,%ax
    ltr %ax
    retq

.globl ap_stop_trap
ap_stop_trap:
    cli
3:  hlt
    jmp 3b

.globl ap_spurious_trap
ap_spurious_trap:
    iretq

.globl ap_touch_mapped_page
ap_touch_mapped_page:
    movabsq $0x100000000,%rdx
    movl (%rdx),%eax
    movl %eax,%gs:48
    movl $1,%gs:44
    sti
4:  movl (%rdx),%eax
    pause
    jmp 4b

.globl ap_shootdown_trap
ap_shootdown_trap:
    pushq %rax
    pushq %rdx
    movl %gs:40,%eax
    cmpl $2,%eax
    jne 5f
    leaq ap_idle_after_stop(%rip),%rdx
    movq %rdx,16(%rsp)
    jmp 7f
5:  movabsq $0x100000000,%rdx
    cmpl $3,%eax
    jne 6f
    invlpg (%rdx)
    jmp 7f
6:
#ifdef EIDOLON_AP_EXEC
    cmpl $5,%eax
    jne 10f
    leaq ap_dispatch_enter(%rip),%rdx
    movq %rdx,16(%rsp)
    jmp 7f
10:
#endif
    cmpl $4,%eax
    jne 8f
    movl (%rdx),%edx
    movl %edx,%gs:48
7:  movl %eax,%gs:44
8:  movabsq $0xfee000b0,%rax
    movl $0,(%rax)
    popq %rdx
    popq %rax
    iretq

ap_idle_after_stop:
    sti
9:  hlt
    jmp 9b


#ifdef EIDOLON_AP_EXEC
.globl ap_dispatch_enter
ap_dispatch_enter:
    cli
    movq %gs:56,%rcx
    andq $-16,%rsp
    subq $32,%rsp
    callq ap_dispatch_loop
    jmp ap_stop_trap

.globl ap_work_wake
ap_work_wake:
    pushq %rax
    movabsq $0xfee000b0,%rax
    movl $0,(%rax)
    popq %rax
    iretq
#endif
