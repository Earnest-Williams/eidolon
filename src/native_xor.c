#include "native_xor.h"

/* Windows x64 ABI: RCX=dest, RDX=left, R8=right, only RAX/YMM0 clobbered.
 * ModRM 01 selects an 8-bit displacement. Generate each displacement from
 * the selected lane width and lane count; never emit arbitrary operands. */
unsigned nx_emit(uint8_t out[NX_POOL], unsigned kind, unsigned force_or) {
    if (kind > NX_AVX2 || force_or > 1 || (!kind && force_or)) return 0;
    volatile uint8_t *fill = out;
    for (unsigned i = 0; i < NX_POOL; ++i) fill[i] = 0xcc;
    if (!kind) return 0;
    unsigned n = 0;
#define PUT(v) out[n++] = (uint8_t)(v)
    const unsigned width = kind == NX_SCALAR ? 8 : 32;
    for (unsigned disp = 0; disp < 64; disp += width) {
        if (kind == NX_SCALAR) {
            PUT(0x48); PUT(0x8b); PUT(0x42); PUT(disp);
            PUT(0x49); PUT(force_or ? 0x0b : 0x33); PUT(0x40); PUT(disp);
            PUT(0x48); PUT(0x89); PUT(0x41); PUT(disp);
        } else {
            PUT(0xc5); PUT(0xfe); PUT(0x6f); PUT(0x42); PUT(disp);
            PUT(0xc4); PUT(0xc1); PUT(0x7d); PUT(force_or ? 0xeb : 0xef); PUT(0x40); PUT(disp);
            PUT(0xc5); PUT(0xfe); PUT(0x7f); PUT(0x41); PUT(disp);
        }
    }
    if (kind == NX_AVX2) { PUT(0xc5); PUT(0xf8); PUT(0x77); } /* vzeroupper */
    PUT(0xc3); /* ret */
#undef PUT
    return n;
}
