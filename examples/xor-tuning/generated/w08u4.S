.text
.globl generated_xor
.p2align 4
generated_xor:
    cmpq $32, %r9
    jb .Ltail
.Lchunk:
    movq 0(%rdx), %r10
    xorq 0(%r8), %r10
    movq %r10, 0(%rcx)
    movq 8(%rdx), %r10
    xorq 8(%r8), %r10
    movq %r10, 8(%rcx)
    movq 16(%rdx), %r10
    xorq 16(%r8), %r10
    movq %r10, 16(%rcx)
    movq 24(%rdx), %r10
    xorq 24(%r8), %r10
    movq %r10, 24(%rcx)
    addq $32, %rcx
    addq $32, %rdx
    addq $32, %r8
    subq $32, %r9
    cmpq $32, %r9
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
