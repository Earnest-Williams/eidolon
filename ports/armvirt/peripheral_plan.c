#include "peripheral.h"

static int power2(uint32_t n) { return n && !(n & (n-1)); }
static int supported(const struct av_caps *c) {
    if (!(c->offered&AV_VERSION_1) || (c->offered&AV_ACCESS_PLATFORM) || !c->qmax) return 0;
    if (c->kind==AV_RNG) return 1;
    if (c->kind!=AV_BLK || !power2(c->logical) || c->logical<512 ||
        c->logical>AV_MAX_DATA || c->sectors<c->logical/512 ||
        c->sectors%(c->logical/512) || !c->segments) return 0;
    return 1;
}

int av_compile(const struct av_caps *c,struct av_plan *p) {
    if (!supported(c)) return 0;
    unsigned q=1;
    while (q<16 && 2*q<=c->qmax) q*=2;
    *p=(struct av_plan){.queue=q};
    if (c->kind==AV_RNG) {
        p->bytes=32; p->count=1; p->ops[0]=(struct av_op){AV_INPUT,32};
        return av_verify(c,p);
    }
    unsigned limit=c->segment_size ? c->segment_size : AV_MAX_DATA;
    unsigned split=q>=4 && c->segments>=2 && c->logical>=1024 && limit>=c->logical/2;
    if (q<4 || (!split && limit<c->logical)) return 0;
    p->bytes=c->logical;
    p->ops[p->count++]=(struct av_op){AV_HEADER,16};
    unsigned n=split?c->logical/2:c->logical;
    p->ops[p->count++]=(struct av_op){AV_INPUT,n};
    if (split) p->ops[p->count++]=(struct av_op){AV_INPUT,n};
    p->ops[p->count++]=(struct av_op){AV_STATUS,1};
    return av_verify(c,p);
}

/* Validate allocator bounds and the wire grammar before touching a queue.
 * No generated operation encodes a physical address, register, or jump. */
int av_verify(const struct av_caps *c,const struct av_plan *p) {
    if (!supported(c) || !power2(p->queue) || p->queue>16 || p->queue>c->qmax ||
        !p->count || p->count>4 || p->count>p->queue) return 0;
    for (unsigned i=p->count;i<4;++i) if (p->ops[i].kind || p->ops[i].bytes) return 0;
    if (c->kind==AV_RNG)
        return p->count==1 && p->bytes==32 && p->ops[0].kind==AV_INPUT && p->ops[0].bytes==32;
    if (p->count<3 || p->bytes!=c->logical || p->count-2u>c->segments ||
        p->ops[0].kind!=AV_HEADER || p->ops[0].bytes!=16 ||
        p->ops[p->count-1].kind!=AV_STATUS || p->ops[p->count-1].bytes!=1) return 0;
    unsigned total=0;
    for (unsigned i=1;i+1<p->count;++i) {
        unsigned n=p->ops[i].bytes;
        if (p->ops[i].kind!=AV_INPUT || !n || n%512 || n>AV_MAX_DATA-total ||
            (c->segment_size && n>c->segment_size)) return 0;
        total+=n;
    }
    return total==p->bytes;
}
