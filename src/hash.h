#ifndef EIDOLON_HASH_H
#define EIDOLON_HASH_H

#include <stdint.h>

void tw_hash(const uint8_t *, unsigned, uint8_t *);
typedef struct { uint32_t s[8]; uint8_t buf[64]; uint64_t n; } tw_sha;
void tw_sha_begin(tw_sha *);
void tw_sha_update(tw_sha *, const uint8_t *, uint64_t);
void tw_sha_end(tw_sha *, uint8_t *);

#ifdef EIDOLON_SHA_X86
/* Caller must gate on SHA, SSE2 and usable XMM state. */
void tw_hash_x86_sha(const uint8_t *, unsigned, uint8_t *);
typedef void (*sha_candidate)(const uint8_t *, unsigned, uint8_t *);
enum sha_choice { SHA_SCALAR, SHA_REJECTED, SHA_VERIFIED };
/* With no candidate, the CPU-specific code is never invoked. 'oracle'
 * already contains the scalar digest of the input and remains the fallback. */
enum sha_choice tw_hash_try(const uint8_t *, unsigned, uint8_t *oracle, sha_candidate);
#endif

#endif
