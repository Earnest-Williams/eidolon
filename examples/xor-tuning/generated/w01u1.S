.text
.globl generated_xor
.p2align 4
generated_xor:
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
