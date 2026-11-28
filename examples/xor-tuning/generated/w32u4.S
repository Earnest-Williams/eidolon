.text
.globl generated_xor
.p2align 4
generated_xor:
    cmpq $128, %r9
    jb .Ltail
.Lchunk:
    vmovdqu 0(%rdx), %ymm0
    vpxor 0(%r8), %ymm0, %ymm0
    vmovdqu %ymm0, 0(%rcx)
    vmovdqu 32(%rdx), %ymm0
    vpxor 32(%r8), %ymm0, %ymm0
    vmovdqu %ymm0, 32(%rcx)
    vmovdqu 64(%rdx), %ymm0
    vpxor 64(%r8), %ymm0, %ymm0
    vmovdqu %ymm0, 64(%rcx)
    vmovdqu 96(%rdx), %ymm0
    vpxor 96(%r8), %ymm0, %ymm0
    vmovdqu %ymm0, 96(%rcx)
    addq $128, %rcx
    addq $128, %rdx
    addq $128, %r8
    subq $128, %r9
    cmpq $128, %r9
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
