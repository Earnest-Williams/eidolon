#include "peripheral.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t rng=0x805c9db3;
static uint32_t draw(void) { rng^=rng<<13; rng^=rng>>17; return rng^=rng<<5; }

/* Separate checker for invariants needed by the MMIO executor. It trusts
 * neither the compiler nor the shape of its output. */
static void sound(const struct av_caps *c,const struct av_plan *p) {
    assert((c->offered&AV_VERSION_1) && !(c->offered&AV_ACCESS_PLATFORM));
    assert(p->queue && p->queue<=16 && !(p->queue&(p->queue-1)) && p->queue<=c->qmax);
    assert(p->count && p->count<=4 && p->count<=p->queue && p->bytes<=4096);
    assert(p->bytes);
    if (c->kind==AV_RNG) {
        assert(p->count==1 && p->bytes==32 && p->ops[0].kind==AV_INPUT && p->ops[0].bytes==32);
        return;
    }
    assert(c->kind==AV_BLK && c->logical==p->bytes && c->logical>=512);
    assert(!(c->logical&(c->logical-1)) && c->sectors>=c->logical/512 && !(c->sectors%(c->logical/512)));
    assert(p->count>=3 && p->count-2u<=c->segments);
    assert(p->ops[0].kind==AV_HEADER && p->ops[0].bytes==16);
    assert(p->ops[p->count-1].kind==AV_STATUS && p->ops[p->count-1].bytes==1);
    size_t len=0;
    for (unsigned i=1;i<p->count-1u;++i) {
        assert(p->ops[i].kind==AV_INPUT && p->ops[i].bytes && !(p->ops[i].bytes%512));
        assert(!c->segment_size || p->ops[i].bytes<=c->segment_size);
        len+=p->ops[i].bytes;
    }
    assert(len==c->logical);
}
int main(void) {
    const struct av_caps cases[]={
        {.kind=AV_BLK,.offered=AV_VERSION_1,.qmax=4,.logical=512,.sectors=64,.segments=1},
        {.kind=AV_BLK,.offered=AV_VERSION_1,.qmax=16,.logical=4096,.sectors=64,.segments=2,.segment_size=2048},
        {.kind=AV_RNG,.offered=AV_VERSION_1,.qmax=1}
    };
    struct av_plan base[3];
    for (unsigned i=0;i<3;++i) assert(av_compile(&cases[i],&base[i]));
    assert(base[0].count==3 && base[1].count==4 && base[2].count==1);
    for (unsigned i=0;i<3;++i) {
        struct av_plan p=base[i];
        p.ops[0].kind=99; assert(!av_verify(&cases[i],&p));
        p=base[i]; p.count=UINT16_MAX; assert(!av_verify(&cases[i],&p));
        p=base[i]; p.bytes=UINT16_MAX; assert(!av_verify(&cases[i],&p));
        p=base[i]; p.queue=3; assert(!av_verify(&cases[i],&p));
    }
    unsigned accepted=0;
    for (unsigned i=0;i<200000;++i) {
        unsigned j=draw()%3;
        struct av_caps c=cases[j];
        struct av_plan p=base[j];
        if (i&1) {
            c.qmax=draw()%40;
            c.logical=256u<<(draw()%7);
            c.sectors=(draw()&1)?(draw()%128)*8:draw();
            c.segments=draw()%5;
            c.segment_size=(draw()%10)*512;
            if (i%11==0) c.offered^=AV_VERSION_1;
            if (i%13==0) c.offered|=AV_ACCESS_PLATFORM;
            if (av_compile(&c,&p)) { assert(av_verify(&c,&p)); sound(&c,&p); ++accepted; }
        } else {
            unsigned char *r=(unsigned char *)&p;
            unsigned times=1+draw()%4;
            while (times--) {
                unsigned at=draw()%sizeof(p),bit=draw()%8;
                r[at]^=(unsigned char)(1u<<bit);
            }
            if (av_verify(&c,&p)) { sound(&c,&p); ++accepted; }
        }
    }
    printf("armvirt driver planner: 200000 capability/bytecode cases, %u accepted safely\n",accepted);
}
