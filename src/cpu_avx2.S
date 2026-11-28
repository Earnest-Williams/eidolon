/* Microsoft x64 ABI: RCX=dst, RDX=left, R8=right. Exactly 32 unaligned bytes. */
.text
.globl cpu_avx2_xor32
.p2align 4
cpu_avx2_xor32:
    vmovdqu (%rdx), %ymm0
    vpxor (%r8), %ymm0, %ymm0
    vmovdqu %ymm0, (%rcx)
    vzeroupper
    retq

/* Microsoft x64 ABI: low words of ECX and EDX; result modulo 2^16 in EAX.
 * Caller must have enabled XMM/YMM state; the VM owns that bracket. */
.globl cpu_avx2_mul16
.p2align 4
cpu_avx2_mul16:
    vmovd %ecx, %xmm0
    vmovd %edx, %xmm1
    vpbroadcastw %xmm0, %ymm0
    vpbroadcastw %xmm1, %ymm1
    vpmullw %ymm1, %ymm0, %ymm0
    vmovd %xmm0, %eax
    movzwl %ax, %eax
    vzeroupper
    retq

#ifdef EIDOLON_NATIVE_XOR
/* Firmware maps this as text, not RWX. The current guest never writes it:
 * the composer writes these bytes only in a successor's on-disk image. */
.p2align 4
.globl eid_native_marker
eid_native_marker:
    .byte 0xe6,0x0b,0x51,0xc9,0x71,0xaf,0x43,0xfe,0x9b,0x12,0xa4,0x76,0xfd,0x88,0x3c,0x56
.globl eid_native_xor64
eid_native_xor64:
    .fill 128, 1, 0xcc
#endif
