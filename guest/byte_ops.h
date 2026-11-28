#ifndef EID_GUEST_BYTE_OPS_H
#define EID_GUEST_BYTE_OPS_H
#include <stddef.h>
#include <stdint.h>

/* Used only with kernel-owned disjoint source/destination ranges.
   The reference is built for A/B timing, not used by default. */
static inline void gu_zero_bytes(void *p,size_t n) {
#ifdef EIDOLON_RT_REF
    volatile uint8_t *d=p;
    for(size_t i=0;i<n;i++) d[i]=0;
#else
    if(!n) return;
    size_t words=n/8,tail=n%8;
    __asm__ volatile("cld; rep stosq":"+D"(p),"+c"(words):"a"(0ULL):"cc","memory");
    if(tail)
        __asm__ volatile("rep stosb":"+D"(p),"+c"(tail):"a"(0):"cc","memory");
#endif
}
static inline void gu_copy_bytes(void *p,const void *q,size_t n) {
#ifdef EIDOLON_RT_REF
    volatile uint8_t *d=p; const uint8_t *s=q;
    for(size_t i=0;i<n;i++) d[i]=s[i];
#else
    if(n) __asm__ volatile("cld; rep movsb":"+D"(p),"+S"(q),"+c"(n)::"cc","memory");
#endif
}
#endif
