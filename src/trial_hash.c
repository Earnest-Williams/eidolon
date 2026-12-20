#include "hash.h"
#ifdef EIDOLON_SHA_X86
#include <immintrin.h>
#endif

/* SHA-256, using the operations and constants in FIPS 180-4. */
static const uint32_t k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u-n)); }
static void schedule(uint32_t w[64], const uint8_t *p) {
    for (unsigned i = 0; i < 16; ++i, p += 4)
        w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    for (unsigned i = 16; i < 64; ++i) {
        const uint32_t x = w[i-15], y = w[i-2];
        w[i] = w[i-16] + (rotr(x,7)^rotr(x,18)^(x>>3)) + w[i-7] + (rotr(y,17)^rotr(y,19)^(y>>10));
    }
}
static void compress(uint32_t *s, const uint8_t *p) {
    uint32_t w[64];
    schedule(w,p);
    uint32_t a=s[0], b=s[1], c=s[2], d=s[3], e=s[4], f=s[5], g=s[6], h=s[7];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t t=h+(rotr(e,6)^rotr(e,11)^rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        uint32_t u=(rotr(a,2)^rotr(a,13)^rotr(a,22))+((a&b)^(a&c)^(b&c));
        h=g; g=f; f=e; e=d+t; d=c; c=b; b=a; a=t+u;
    }
    s[0]+=a; s[1]+=b; s[2]+=c; s[3]+=d; s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
}
#ifdef EIDOLON_SHA_X86
/* SHA256RNDS2 alternates the two state halves in Intel's XMM lane order.
 * The portable schedule and padding are unchanged; only the rounds differ.
 * No SSSE3, SSE4, AVX, or privileged instructions in the accelerated body. */
__attribute__((target("sha,sse2"),noinline))
static void compress_x86_sha(uint32_t *s, const uint8_t *p) {
    uint32_t w[64], even[4], odd[4];
    schedule(w,p);
    __m128i abef = _mm_setr_epi32(s[5],s[4],s[1],s[0]);
    __m128i cdgh = _mm_setr_epi32(s[7],s[6],s[3],s[2]);
    for (unsigned i=0; i<64; i+=4) {
        const __m128i m=_mm_setr_epi32(w[i]+k[i],w[i+1]+k[i+1],w[i+2]+k[i+2],w[i+3]+k[i+3]);
        cdgh=_mm_sha256rnds2_epu32(cdgh,abef,m);
        abef=_mm_sha256rnds2_epu32(abef,cdgh,_mm_shuffle_epi32(m,0x0e));
    }
    _mm_storeu_si128((__m128i *)(void *)even,abef);
    _mm_storeu_si128((__m128i *)(void *)odd,cdgh);
    s[0]+=even[3]; s[1]+=even[2]; s[2]+=odd[3]; s[3]+=odd[2];
    s[4]+=even[1]; s[5]+=even[0]; s[6]+=odd[1]; s[7]+=odd[0];
}
#endif
typedef void (*sha_compressor)(uint32_t *, const uint8_t *);
static void hash(const uint8_t *p, unsigned n, uint8_t *out, sha_compressor block) {
    uint32_t s[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const uint32_t bits_lo=(uint32_t)n << 3, bits_hi=(uint32_t)n >> 29;
    while (n >= 64) { block(s,p); p+=64; n-=64; }
    uint8_t tail[64];
    for (unsigned i=0; i<64; ++i) tail[i]=i<n?p[i]:0;
    tail[n]=0x80;
    if (n>=56) { block(s,tail); for (unsigned i=0; i<56; ++i) tail[i]=0; }
    for (unsigned i=0; i<4; ++i) {
        tail[63-i]=(uint8_t)(bits_lo>>(8u*i));
        tail[59-i]=(uint8_t)(bits_hi>>(8u*i));
    }
    block(s,tail);
    for (unsigned i=0; i<32; ++i) out[i]=(uint8_t)(s[i/4]>>(24u-8u*(i%4)));
}

/* Streaming form, scalar only: the same digest as tw_hash over the
   concatenation of every update. */
void tw_sha_begin(tw_sha *h) {
    static const uint32_t iv[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                 0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    for (unsigned i=0; i<8; ++i) h->s[i]=iv[i];
    h->n=0;
}
/* Byte by byte into the buffer: a plain copy loop would become a call to
   memcpy, which the freestanding kernels do not have. */
void tw_sha_update(tw_sha *h, const uint8_t *p, uint64_t n) {
    unsigned used=(unsigned)(h->n&63);
    h->n+=n;
    while (n) {
        if (!used && n>=64) { compress(h->s,p); p+=64; n-=64; continue; }
        h->buf[used++]=*p++;
        --n;
        if (used==64) { compress(h->s,h->buf); used=0; }
    }
}
void tw_sha_end(tw_sha *h, uint8_t *out) {
    const uint64_t bits=h->n<<3;
    unsigned used=(unsigned)(h->n&63);
    h->buf[used++]=0x80;
    if (used>56) {
        while (used<64) h->buf[used++]=0;
        compress(h->s,h->buf);
        used=0;
    }
    while (used<56) h->buf[used++]=0;
    for (unsigned i=0; i<8; ++i) h->buf[63-i]=(uint8_t)(bits>>(8u*i));
    compress(h->s,h->buf);
    for (unsigned i=0; i<32; ++i) out[i]=(uint8_t)(h->s[i/4]>>(24u-8u*(i%4)));
}

void tw_hash(const uint8_t *p, unsigned n, uint8_t *out) {
    hash(p,n,out,compress);
}
#ifdef EIDOLON_SHA_X86
void tw_hash_x86_sha(const uint8_t *p, unsigned n, uint8_t *out) {
    hash(p,n,out,compress_x86_sha);
}
static int digest_equal(const uint8_t *a,const uint8_t *b) {
    for (unsigned i=0;i<32;++i) if (a[i]!=b[i]) return 0;
    return 1;
}
enum sha_choice tw_hash_try(const uint8_t *data,unsigned n,uint8_t *oracle,sha_candidate candidate) {
    static const uint8_t abc[]={'a','b','c'};
    static const uint8_t known[32]={
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
    uint8_t h[32];
    if (!candidate) return SHA_SCALAR;
    candidate(abc,sizeof abc,h);
    if (!digest_equal(h,known)) return SHA_REJECTED;
    candidate(data,n,h);
    if (!digest_equal(h,oracle)) return SHA_REJECTED;
    for (unsigned i=0;i<32;++i) oracle[i]=h[i];
    return SHA_VERIFIED;
}
#endif
