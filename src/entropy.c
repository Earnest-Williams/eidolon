#include "entropy.h"
#include "hash.h"

static const uint8_t tag[16]={'E','I','D','O','L','O','N','-','E','N','T','R','O','P','Y','1'};

static void wipe(void *p,size_t n) {
    volatile uint8_t *b=(volatile uint8_t *)p;
    while(n--) *b++=0;
}

#if defined(__x86_64__)
static void cpuid(unsigned leaf,unsigned sub,unsigned r[4]) {
    __asm__ volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(leaf),"c"(sub));
}
static int x86_rdseed(void *ctx,uint64_t *out) {
    (void)ctx;
    unsigned char ok;
    __asm__ volatile("rdseed %0; setc %1":"=r"(*out),"=qm"(ok)::"cc");
    if(!ok) __asm__ volatile("pause");
    return ok;
}
static int x86_rdrand(void *ctx,uint64_t *out) {
    (void)ctx;
    unsigned char ok;
    __asm__ volatile("rdrand %0; setc %1":"=r"(*out),"=qm"(ok)::"cc");
    return ok;
}
#endif

/* Continuous tests on one raw sample. Any status other than ENT_OK latches. */
static unsigned health(ent_state *s,uint64_t v) {
    /* Repetition count with cutoff 2: a 64-bit sample assumed to carry
       48 bits of min-entropy repeats by chance with probability 2^-48.
       All-zero and all-ones words are the known stuck-at signatures. */
    if((s->have_last && v==s->last) || v==0 || v==UINT64_MAX) return ENT_REPETITION;
    s->last=v; s->have_last=1;
    for(unsigned i=0;i<8;i++) {
        const uint8_t b=(uint8_t)(v>>(8*i));
        if(!s->apt_seen) { s->apt_reference=b; s->apt_count=1; s->apt_seen=1; continue; }
        if(b==s->apt_reference && ++s->apt_count>=ENT_APT_CUTOFF) return ENT_PROPORTION;
        if(++s->apt_seen==ENT_APT_WINDOW) s->apt_seen=0;
    }
    return ENT_OK;
}

static unsigned sample(ent_state *s,uint64_t *out) {
    if(s->status!=ENT_OK) return s->status;
    if(!s->raw) return ENT_UNAVAILABLE;
    for(unsigned attempt=0;attempt<s->retries;attempt++) {
        uint64_t v;
        if(!s->raw(s->ctx,&v)) { ++s->empty; continue; }
        ++s->samples;
        const unsigned rc=health(s,v);
        if(rc) { s->status=rc; return rc; }
        *out=v;
        return ENT_OK;
    }
    return ENT_UNAVAILABLE;
}

unsigned ent_init(ent_state *s,ent_raw raw,void *ctx,unsigned source,unsigned retries) {
    wipe(s,sizeof(*s));
    s->raw=raw; s->ctx=ctx; s->source=raw?source:ENT_NONE; s->retries=retries?retries:1;
    s->status=raw?ENT_OK:ENT_UNAVAILABLE;
    for(unsigned i=0;i<ENT_STARTUP_SAMPLES && !s->status;i++) {
        uint64_t v;
        const unsigned rc=sample(s,&v);
        /* An empty source at startup is a startup failure: the tests did
           not see enough samples to vouch for it. */
        if(rc==ENT_UNAVAILABLE) s->status=ENT_STARTUP;
    }
    return s->status;
}

unsigned ent_select(ent_state *s,const ent_candidate *preferred,const ent_candidate *fallback) {
    const int has_fallback=fallback && fallback->raw;
    if(preferred && preferred->raw) {
        const unsigned rc=ent_init(s,preferred->raw,preferred->ctx,preferred->source,preferred->retries);
        if(rc!=ENT_STARTUP || !has_fallback) return rc;
    }
    if(!has_fallback) return ent_init(s,0,0,ENT_NONE,0);
    return ent_init(s,fallback->raw,fallback->ctx,fallback->source,fallback->retries);
}

unsigned ent_detect(ent_state *s) {
    ent_raw seed=0, rand=0;
#if defined(__x86_64__)
    unsigned r[4];
    cpuid(0,0,r);
    const unsigned max=r[0];
    if(max>=7) {
        cpuid(7,0,r);
        if(r[1]&(1u<<18)) seed=x86_rdseed;
    }
    cpuid(1,0,r);
    if(r[2]&(1u<<30)) rand=x86_rdrand;
#endif
    /* Retries follow Intel's guidance: RDSEED may be empty for a while
       under load, RDRAND should succeed within ten attempts. */
    const ent_candidate preferred={seed,0,ENT_RDSEED,1024}, fallback={rand,0,ENT_RDRAND,10};
    return ent_select(s,&preferred,&fallback);
}

unsigned ent_fill(ent_state *s,void *out,size_t n) {
    uint8_t *dst=(uint8_t *)out;
    const size_t requested=n;
    uint8_t in[sizeof(tag)+8+8*ENT_SAMPLES_PER_BLOCK], digest[ENT_BLOCK];
    unsigned rc=ENT_OK;
    while(n && !rc) {
        for(unsigned i=0;i<sizeof(tag);i++) in[i]=tag[i];
        for(unsigned i=0;i<8;i++) in[sizeof(tag)+i]=(uint8_t)(s->counter>>(8*i));
        for(unsigned k=0;k<ENT_SAMPLES_PER_BLOCK && !rc;k++) {
            uint64_t v=0;
            rc=sample(s,&v);
            for(unsigned i=0;i<8;i++) in[sizeof(tag)+8+8*k+i]=(uint8_t)(v>>(8*i));
        }
        if(rc) break;
        ++s->counter;
        tw_hash(in,sizeof(in),digest);
        const size_t take=n<ENT_BLOCK?n:ENT_BLOCK;
        for(size_t i=0;i<take;i++) *dst++=digest[i];
        n-=take;
    }
    wipe(in,sizeof(in)); wipe(digest,sizeof(digest));
    if(rc) wipe(out,requested);
    return rc;
}

int ent_efs(void *ctx,uint8_t out[16]) {
    return ent_fill((ent_state *)ctx,out,16)==ENT_OK;
}

const char *ent_source_name(unsigned source) {
    switch(source) {
    case ENT_RDSEED: return "rdseed";
    case ENT_RDRAND: return "rdrand";
    case ENT_TEST: return "test";
    default: return "none";
    }
}

const char *ent_status_name(unsigned status) {
    switch(status) {
    case ENT_OK: return "ok";
    case ENT_REPETITION: return "repetition-test-failed";
    case ENT_PROPORTION: return "proportion-test-failed";
    case ENT_STARTUP: return "startup-test-failed";
    default: return "unavailable";
    }
}
