#include "hash.h"
#include "probe_data.h"
#include <assert.h>
#include <cpuid.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned calls;
static void bad_vector(const uint8_t *p,unsigned n,uint8_t *h) {
    ++calls; tw_hash(p,n,h); h[0]^=1;
}
static void bad_payload(const uint8_t *p,unsigned n,uint8_t *h) {
    ++calls; tw_hash(p,n,h); if (n>3) h[31]^=1;
}
static unsigned have_sha(void) {
    unsigned a,b,c,d;
    return __get_cpuid_count(7,0,&a,&b,&c,&d) && (b&(1u<<29)) &&
           __get_cpuid(1,&a,&b,&c,&d) && (d&(1u<<26));
}
int main(int argc,char **argv) {
    assert(argc==2);
    uint8_t data[PROBE_DATA_SIZE], baseline[32], h[32];
    FILE *f=fopen(argv[1],"rb");
    assert(f && fread(data,1,sizeof data,f)==sizeof data && fgetc(f)==EOF && !ferror(f));
    assert(!fclose(f));
    tw_hash(data,sizeof data,baseline);
    assert(!memcmp(baseline,fixture_sha,sizeof baseline));
    memcpy(h,baseline,sizeof h);
    assert(tw_hash_try(data,sizeof data,h,0)==SHA_SCALAR && !calls && !memcmp(h,baseline,32));
    assert(tw_hash_try(data,sizeof data,h,bad_vector)==SHA_REJECTED && calls==1 && !memcmp(h,baseline,32));
    assert(tw_hash_try(data,sizeof data,h,bad_payload)==SHA_REJECTED && calls==3 && !memcmp(h,baseline,32));
    puts("PASS: packaged storage fixture, unavailable path, vector rejection, payload rejection");
    if (!have_sha()) { puts("SKIP: host lacks SHA-NI"); return EXIT_SUCCESS; }
    assert(tw_hash_try(data,sizeof data,h,tw_hash_x86_sha)==SHA_VERIFIED && !memcmp(h,baseline,32));
    for (unsigned n=0;n<=sizeof data;++n) {
        tw_hash(data,n,baseline); tw_hash_x86_sha(data,n,h);
        assert(!memcmp(h,baseline,32));
    }
    puts("PASS: hardware SHA-NI on fixture and all 4097 prefix lengths (including padding boundaries)");
}
