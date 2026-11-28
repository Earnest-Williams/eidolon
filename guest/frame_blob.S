.section .rdata,"dr"
.globl gu_blob_start,gu_blob_end
gu_blob_start:
    /* Same-page mode initializes a private page; two-page mode reads
       every byte from the loan and writes only to owned output. */
    movzbl (%rsi),%edx
    movl $4096,%ecx
    cld
    cmpq %rdi,%rsi
    jne 1f
    rep stosb
    jmp 2f
1:
    movb (%rsi),%r8b
    xorb %al,%r8b
    movb %r8b,(%rdi)
    incq %rsi
    incq %rdi
    decl %ecx
    jnz 1b
2:
    movl %edx,%eax
    int $128
gu_blob_end:
