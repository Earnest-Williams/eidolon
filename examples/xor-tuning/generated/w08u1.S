.text
.globl generated_xor
.p2align 4
generated_xor:
    cmpq $8, %r9
    jb .Ltail
.Lchunk:
    movq 0(%rdx), %r10
    xorq 0(%r8), %r10
    movq %r10, 0(%rcx)
    addq $8, %rcx
    addq $8, %rdx
    addq $8, %r8
    subq $8, %r9
    cmpq $8, %r9
    jae .Lchunk
.Ltail:
    testq %r9, %r9
    jz .Ldone
.Lbyte:
    movb (%rdx), %r10b
    xorb (%r8), %r10b
    movb %r10b, (%rcx)
    incq %r8
    incq %rdx
    incq %rcx
    decq %r9
    jnz .Lbyte
.Ldone:
    retq
