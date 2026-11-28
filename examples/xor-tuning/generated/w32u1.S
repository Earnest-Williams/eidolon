.text
.globl generated_xor
.p2align 4
generated_xor:
    cmpq $32, %r9
    jb .Ltail
.Lchunk:
    vmovdqu 0(%rdx), %ymm0
    vpxor 0(%r8), %ymm0, %ymm0
    vmovdqu %ymm0, 0(%rcx)
    addq $32, %rcx
    addq $32, %rdx
    addq $32, %r8
    subq $32, %r9
    cmpq $32, %r9
    jae .Lchunk
    vzeroupper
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
