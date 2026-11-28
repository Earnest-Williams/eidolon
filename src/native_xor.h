#ifndef EIDOLON_NATIVE_XOR_H
#define EIDOLON_NATIVE_XOR_H
#include <stdint.h>
enum { NX_NONE, NX_SCALAR, NX_AVX2, NX_PREFIX = 16, NX_POOL = 128 };
/* A bounded x64 encoder for one audited operation over exactly 64 bytes.
 * Its inputs are an ISA choice and an internal semantic-test fixture flag,
 * not executable input, register indices or addresses from the disk. */
unsigned nx_emit(uint8_t out[NX_POOL], unsigned kind, unsigned force_or);
#endif
