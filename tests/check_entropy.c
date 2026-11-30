#include "entropy.h"
#include "hash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while(0)

typedef struct { uint64_t state; unsigned good, empty_after, empty_for, calls, bias; uint64_t stuck; } source;

static uint64_t splitmix(uint64_t *x) {
    uint64_t z=(*x+=UINT64_C(0x9e3779b97f4a7c15));
    z=(z^(z>>30))*UINT64_C(0xbf58476d1ce4e5b9);
    z=(z^(z>>27))*UINT64_C(0x94d049bb133111eb);
    return z^(z>>31);
}
static int good(void *ctx,uint64_t *out) {
    source *s=ctx; ++s->calls;
    *out=splitmix(&s->state);
    return 1;
}
/* After 'good' samples, return the stuck value (AMD all-ones failure). */
static int sticks(void *ctx,uint64_t *out) {
    source *s=ctx; ++s->calls;
    *out=s->calls>s->good?s->stuck:splitmix(&s->state);
    return 1;
}
/* Words never repeat, but byte 0x5a carries a quarter of the mass. */
static int biased(void *ctx,uint64_t *out) {
    source *s=ctx; ++s->calls;
    uint64_t v=splitmix(&s->state);
    for(unsigned i=0;i<8;i++) if(((v>>(8*i+3))&3)==0) v=(v&~(UINT64_C(0xff)<<(8*i)))|(UINT64_C(0x5a)<<(8*i));
    if(s->calls<=s->good) v=splitmix(&s->state);
    *out=v;
    return 1;
}
/* Empty for empty_for calls starting after empty_after successful calls. */
static int flaky(void *ctx,uint64_t *out) {
    source *s=ctx; ++s->calls;
    if(s->calls>s->empty_after && s->calls<=s->empty_after+s->empty_for) return 0;
    *out=splitmix(&s->state);
    return 1;
}
static uint64_t nth(uint64_t n) {
    uint64_t x=0, v=0;
    while(n--) v=splitmix(&x);
    return v;
}

static int zero(const uint8_t *p,size_t n) {
    for(size_t i=0;i<n;i++) if(p[i]) return 0;
    return 1;
}

int main(void) {
    ent_state e;
    uint8_t a[100],b[100];

    /* A uniform source passes startup and a long run without a false alarm. */
    source s={.state=1};
    CHECK(ent_init(&e,good,&s,ENT_TEST,1)==ENT_OK);
    CHECK(s.calls==ENT_STARTUP_SAMPLES);
    for(unsigned i=0;i<40000;i++) CHECK(ent_fill(&e,a,sizeof(a))==ENT_OK);
    CHECK(ent_fill(&e,b,sizeof(b))==ENT_OK);
    CHECK(memcmp(a,b,sizeof(a)));
    CHECK(!strcmp(ent_source_name(e.source),"test") && !strcmp(ent_status_name(e.status),"ok"));
    uint8_t id[16];
    CHECK(ent_efs(&e,id) && !zero(id,sizeof(id)));

    /* Known answer: one block is SHA-256(tag, counter, eight samples). The
       first block uses samples 1025 to 1032, after the startup samples. */
    source c={0};
    CHECK(ent_init(&e,good,&c,ENT_TEST,1)==ENT_OK);
    uint8_t in[16+8+64],want[32],got[40];
    memcpy(in,"EIDOLON-ENTROPY1",16);
    memset(in+16,0,8);
    for(unsigned k=0;k<8;k++) for(unsigned i=0;i<8;i++) in[24+8*k+i]=(uint8_t)(nth(ENT_STARTUP_SAMPLES+1+k)>>(8*i));
    tw_hash(in,sizeof(in),want);
    CHECK(ent_fill(&e,got,sizeof(got))==ENT_OK);
    CHECK(!memcmp(got,want,32));
    in[16]=1;
    for(unsigned k=0;k<8;k++) for(unsigned i=0;i<8;i++) in[24+8*k+i]=(uint8_t)(nth(ENT_STARTUP_SAMPLES+9+k)>>(8*i));
    tw_hash(in,sizeof(in),want);
    CHECK(!memcmp(got+32,want,8));

    /* A constant source fails startup. */
    source stuck={.good=0,.stuck=UINT64_C(0x1234)};
    CHECK(ent_init(&e,sticks,&stuck,ENT_TEST,1)==ENT_REPETITION);
    CHECK(ent_fill(&e,a,1)==ENT_REPETITION);

    /* All-ones after startup: refused, latched, and no partial output. */
    source ones={.state=7,.good=ENT_STARTUP_SAMPLES+20,.stuck=UINT64_MAX};
    CHECK(ent_init(&e,sticks,&ones,ENT_TEST,1)==ENT_OK);
    memset(a,0xee,sizeof(a));
    CHECK(ent_fill(&e,a,sizeof(a))==ENT_REPETITION);
    CHECK(zero(a,sizeof(a)));
    ones.good=UINT32_MAX;
    CHECK(ent_fill(&e,a,16)==ENT_REPETITION);
    CHECK(!ent_efs(&e,id));

    /* All-zero words are refused even on the first sample. */
    source zeros={.stuck=0};
    CHECK(ent_init(&e,sticks,&zeros,ENT_TEST,1)==ENT_REPETITION);

    /* A heavily biased byte distribution fails the proportion test. */
    source bias={.state=3};
    CHECK(ent_init(&e,biased,&bias,ENT_TEST,1)==ENT_PROPORTION);
    source late={.state=3,.good=ENT_STARTUP_SAMPLES};
    CHECK(ent_init(&e,biased,&late,ENT_TEST,1)==ENT_OK);
    unsigned rc=ENT_OK;
    for(unsigned i=0;i<64 && !rc;i++) rc=ent_fill(&e,a,sizeof(a));
    CHECK(rc==ENT_PROPORTION);

    /* A briefly empty source is retried within the bound. */
    source brief={.state=9,.empty_after=ENT_STARTUP_SAMPLES,.empty_for=3};
    CHECK(ent_init(&e,flaky,&brief,ENT_TEST,10)==ENT_OK);
    CHECK(ent_fill(&e,a,sizeof(a))==ENT_OK && e.empty==3);

    /* An exhausted source is unavailable for that call, not latched. */
    source dry={.state=9,.empty_after=ENT_STARTUP_SAMPLES,.empty_for=25};
    CHECK(ent_init(&e,flaky,&dry,ENT_TEST,10)==ENT_OK);
    memset(a,0xee,sizeof(a));
    CHECK(ent_fill(&e,a,sizeof(a))==ENT_UNAVAILABLE);
    CHECK(zero(a,sizeof(a)));
    CHECK(ent_fill(&e,a,sizeof(a))==ENT_UNAVAILABLE);
    CHECK(ent_fill(&e,a,sizeof(a))==ENT_OK);

    /* Empty during startup is a startup failure; no source is unavailable. */
    source cold={.state=9,.empty_after=10,.empty_for=100};
    CHECK(ent_init(&e,flaky,&cold,ENT_TEST,10)==ENT_STARTUP);
    CHECK(ent_init(&e,0,0,ENT_TEST,0)==ENT_UNAVAILABLE && e.source==ENT_NONE);
    CHECK(ent_fill(&e,a,1)==ENT_UNAVAILABLE && !ent_efs(&e,id));

    /* Selection: an empty preferred source falls back; an unhealthy one does
       not; a missing preferred source uses the fallback directly. */
    source starved={.state=9,.empty_after=0,.empty_for=UINT32_MAX}, backup={.state=11};
    ent_candidate seed={flaky,&starved,ENT_RDSEED,4}, rand={good,&backup,ENT_RDRAND,1};
    CHECK(ent_select(&e,&seed,&rand)==ENT_OK && e.source==ENT_RDRAND);
    CHECK(starved.calls==4 && backup.calls==ENT_STARTUP_SAMPLES);
    source bad={.stuck=UINT64_C(0x77)}, spare={.state=13};
    ent_candidate unhealthy={sticks,&bad,ENT_RDSEED,4}, second={good,&spare,ENT_RDRAND,1};
    CHECK(ent_select(&e,&unhealthy,&second)==ENT_REPETITION && e.source==ENT_RDSEED && !spare.calls);
    source plain={.state=15};
    ent_candidate absent={0,0,ENT_RDSEED,4}, only={good,&plain,ENT_RDRAND,1};
    CHECK(ent_select(&e,&absent,&only)==ENT_OK && e.source==ENT_RDRAND);
    CHECK(ent_select(&e,&absent,&absent)==ENT_UNAVAILABLE && e.source==ENT_NONE);
    source dry2={.state=9,.empty_after=0,.empty_for=UINT32_MAX};
    ent_candidate lone={flaky,&dry2,ENT_RDSEED,4};
    CHECK(ent_select(&e,&lone,0)==ENT_STARTUP);

    /* The host CPU's own instruction, when it has one. */
    rc=ent_detect(&e);
    printf("host entropy source: %s %s\n",ent_source_name(e.source),ent_status_name(rc));
    if(e.source!=ENT_NONE) {
        CHECK(rc==ENT_OK);
        CHECK(ent_fill(&e,a,sizeof(a))==ENT_OK && ent_fill(&e,b,sizeof(b))==ENT_OK && memcmp(a,b,sizeof(a)));
    }
    puts("Entropy: health tests, latching, retry bounds, known-answer conditioning PASS");
    return 0;
}
