/* Q35 workbench fixture. Observe at least 70 elapsed seconds in the guest,
   crossing both the factory ceiling and 2^32 native 16 ns ticks. */
.global _start
.text
_start:
    movabs $0x100204058, %r12  /* GU_MAIL + offsetof(ei_request, bytes) */
    xor %r13d, %r13d
1:
    mov $8, %eax             /* GU_CLOCK, monotonic */
    xor %edi, %edi
    int $0x80
    test %rax, %rax
    jz 3f
    mov (%r12), %rax
    test %r13, %r13
    jnz 2f
    lea 71(%rax), %r13
2:
    cmp %r13, %rax
    jb 1b
    xor %edi, %edi
    jmp 4f
3:
    mov $1, %edi
4:
    mov $4, %eax             /* GU_EXIT */
    int $0x80
    ud2
.section .note.GNU-stack,"",@progbits
