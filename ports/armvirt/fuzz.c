/* Deterministic parser robustness campaign. No device I/O or VM guest access. */
#include "fdt.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t state=0xe1d029u;
static uint32_t rng(void) {
    state^=state<<13; state^=state>>17; return state^=state<<5;
}
static void w32(uint8_t *p,uint32_t n) {
    for (unsigned i=0;i<4;++i) p[i]=(uint8_t)(n>>(24-8*i));
}
struct watch {const uint8_t *p; size_t n; unsigned depth,nodes,props,reservations;};
static int event(void *v,enum av_event type,const char *name,const uint8_t *p,uint32_t n) {
    struct watch *w=v;
    if (type==AV_BEGIN || type==AV_PROP) {
        assert((const uint8_t *)name>=w->p && (const uint8_t *)name<w->p+w->n);
        assert(memchr(name,0,w->n-(size_t)((const uint8_t *)name-w->p)));
    }
    if (type==AV_BEGIN) { ++w->nodes; assert(++w->depth<=32); }
    if (type==AV_END) { assert(w->depth); --w->depth; }
    if (type==AV_PROP || type==AV_RESERVE) {
        assert(p>=w->p && p<=w->p+w->n && (size_t)(p-w->p)<=w->n && n<=w->n-(size_t)(p-w->p));
        if (type==AV_PROP) { assert(w->depth); ++w->props; }
        else { assert(!w->depth && n==16); ++w->reservations; }
    }
    return 1;
}
static void check(const char *path) {
    FILE *f=fopen(path,"rb");
    assert(f && !fseek(f,0,SEEK_END));
    long bytes=ftell(f); assert(bytes>=40 && bytes<2097152 && !fseek(f,0,SEEK_SET));
    uint8_t *b=malloc((size_t)bytes),*c=malloc((size_t)bytes);
    assert(b && c && fread(b,1,(size_t)bytes,f)==(size_t)bytes);
    fclose(f);
    const uint32_t original_size=av_be32(b+4), so=av_be32(b+8), sl=av_be32(b+36);
    const uint32_t strings=av_be32(b+12)+av_be32(b+32);
    const uint32_t used=so+sl>strings ? so+sl : strings;
    assert(original_size<=(uint32_t)bytes && used<=original_size && av_fdt(b,original_size,0,0));
    /* QEMU pads its dump to one MiB. Mutate the occupied extent after
       validating the original, so copying padding does not dominate fuzzing. */
    const uint32_t size=used;
    w32(b+4,size);
    assert(av_fdt(b,size,0,0));
    struct watch good={.p=b,.n=size};
    assert(av_fdt(b,size,event,&good) && good.nodes && !good.depth);
    for (unsigned i=0;i<40;++i) assert(!av_fdt(b,i,0,0));
    assert(!av_fdt(b,size-1,0,0));
    memcpy(c,b,size); w32(c+so+sl-4,1); assert(!av_fdt(c,size,0,0));
    memcpy(c,b,size); w32(c+8,size-2); assert(!av_fdt(c,size,0,0));
    memcpy(c,b,size); w32(c+4,UINT32_MAX); assert(!av_fdt(c,size,0,0));
    unsigned accepted=0,rejected=0;
    /* Copy only to exact acquired size on truncations, not a padded buffer
       that would hide parser reads beyond the supplied end from ASan. */
    for (unsigned i=0;i<50000;++i) {
        uint32_t n=(i%4==0)?rng()%size:size;
        uint8_t *x=malloc(n?n:1); assert(x);
        memcpy(x,b,n);
        if (n==size && i%4==1) {
            unsigned k=rng()%40;
            x[k]^=(uint8_t)(1u<<(rng()%8u));
        } else if (n==size && i%4==2) {
            unsigned k=so+(rng()%(sl/4))*4;
            w32(x+k,rng());
        } else if (n) {
            for (unsigned j=0,k=1+(rng()%8);j<k;++j) {
                unsigned off=rng()%(n<used?n:used);
                x[off]^=(uint8_t)(1u<<(rng()%8u));
            }
        }
        struct watch w={.p=x,.n=n};
        int val=av_fdt(x,n,0,0);
        assert(val==av_fdt(x,n,event,&w));
        if (val) { assert(w.nodes && !w.depth); ++accepted; }
        else ++rejected;
        free(x);
    }
    assert(accepted && rejected);
    printf("PASS %s: baseline %u nodes, %u properties, %u reservations; 50000 mutations (%u accepted, %u rejected)\n",
           path,good.nodes,good.props,good.reservations,accepted,rejected);
    free(b); free(c);
}
int main(int argc,char **argv) {
    assert(argc>1);
    for (int i=1;i<argc;++i) check(argv[i]);
}
