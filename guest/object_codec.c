#include "object_codec.h"

/* Bounded decoder for the independent LZ4 block format. No framing,
 * dictionaries, callbacks, heap allocation, or filesystem authority. */
static int extension(const uint8_t *src,size_t n,size_t *at,size_t *length,size_t limit) {
    if(*length>limit) return 0;
    if(*length!=15) return 1;
    for(;;) {
        if(*at==n) return 0;
        unsigned v=src[(*at)++];
        if(v>limit-*length) return 0;
        *length+=v;
        if(v!=255) return 1;
    }
}
#ifdef OC_HOST
int oc_lz4(const uint8_t *src,size_t n,uint8_t *out,size_t cap)
#else
static int oc_lz4(const uint8_t *src,size_t n,uint8_t *out,size_t cap)
#endif
{
    size_t at=0,pos=0,last_match=0;
    int matched=0;
    if(!n || cap>OC_MAX || n>OC_ENCODED_MAX) return -1;
    while(at<n) {
        unsigned token=src[at++];
        size_t literals=token>>4;
        if(!extension(src,n,&at,&literals,cap-pos) || literals>n-at) return -1;
        for(size_t i=0;i<literals;i++) out[pos++]=src[at++];
        if(at==n) {
            if(matched && (literals<5 || pos-last_match<12)) return -1;
            return (int)pos;
        }
        if(n-at<2 || cap-pos<4) return -1;
        unsigned offset=src[at]|((unsigned)src[at+1]<<8); at+=2;
        if(!offset || offset>pos) return -1;
        size_t match=token&15;
        if(!extension(src,n,&at,&match,cap-pos-4)) return -1;
        matched=1;
        last_match=pos;
        for(size_t i=0;i<match+4;i++) { out[pos]=out[pos-offset]; ++pos; }
    }
    return -1; /* every block ends in a literal sequence */
}
#ifndef OC_HOST
__attribute__((section(".text.gu_entry"),noreturn))
void gu_entry(uint64_t mode,uint64_t n,uint64_t want,uint64_t spin) {
    uint8_t *const out=(uint8_t *)(uintptr_t)OC_OUT;
    const uint8_t *const in=(const uint8_t *)(uintptr_t)OC_IN;
#if EIDOLON_CODEC_TEST
    if(spin) for(;;) __asm__ volatile("pause");
#else
    (void)spin;
#endif
    int got=-1;
    if(want<=OC_MAX && n<=OC_ENCODED_MAX) {
        if(mode==OC_ZERO && !n) {
            volatile uint8_t *p=out;
            for(size_t i=0;i<want;i++) p[i]=0;
            got=(int)want;
        } else if(mode==OC_LZ4) got=oc_lz4(in,n,out,want);
    }
    __asm__ volatile("int $0x80" :: "a"((uint64_t)OC_FINISH),"d"((uint64_t)(int64_t)got) : "memory","cc");
    for(;;) __asm__ volatile("pause");
}
#endif
