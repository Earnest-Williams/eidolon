#include "../guest/backing_spans.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MIB=1024*1024, STRIDE=48, PAGES=20*MIB/BP_PAGE };
static uint8_t map[4][STRIDE];
static void le(uint8_t *p,uint64_t v,unsigned n) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(8*i));
}
static void desc(unsigned slot,unsigned type,uint64_t base,uint64_t pages,uint64_t attr) {
    uint8_t *d=map[slot];
    le(d,type,4); le(d+8,base,8); le(d+24,pages,8); le(d+32,attr,8);
}
int main(void) {
    const eidolon_handoff h={.memory_map=map,.map_bytes=sizeof(map),
        .descriptor_bytes=STRIDE,.descriptor_version=1};
    bp_plan p={0};
    /* Unsorted firmware order with an occupied hole, no 20 MiB run. */
    desc(0,7,64*MIB,8*MIB/BP_PAGE,8);
    desc(1,2,28*MIB,4*MIB/BP_PAGE,8);
    desc(2,7,16*MIB,12*MIB/BP_PAGE,8);
    desc(3,7,80*MIB,16*MIB/BP_PAGE,UINT64_C(1)<<63|8);
    assert(bp_select(&h,PAGES,0,0,&p) && p.used==2 && p.pages==PAGES);
    for(unsigned i=0;i<PAGES;i++) {
        unsigned which=UINT32_MAX,index=UINT32_MAX;
        uint64_t a=bp_address(&p,i,&which);
        unsigned split=8*MIB/BP_PAGE;
        uint64_t expected=i<split?64*MIB+(uint64_t)i*BP_PAGE:
            16*MIB+(uint64_t)(i-split)*BP_PAGE;
        assert(a==expected && which==(i>=split) && bp_index(&p,a,&index) && index==i);
    }
    unsigned index=17;
    assert(!bp_address(&p,PAGES,0) && !bp_index(&p,28*MIB,&index) && index==17 &&
           !bp_index(&p,16*MIB+1,&index));
    bp_plan previous=p;
    desc(1,2,27*MIB,4*MIB/BP_PAGE,8);
    assert(!bp_select(&h,PAGES,0,0,&p) && !memcmp(&p,&previous,sizeof(p)));
    desc(1,7,64*MIB,1,8);
    assert(!bp_select(&h,PAGES,0,0,&p) && !memcmp(&p,&previous,sizeof(p)));
    desc(1,2,UINT64_MAX&~(uint64_t)(BP_PAGE-1),2,8);
    assert(!bp_select(&h,PAGES,0,0,&p) && !memcmp(&p,&previous,sizeof(p)));
    desc(1,2,28*MIB,4*MIB/BP_PAGE,8);
    assert(!bp_select(&h,PAGES+1,0,0,&p) && !memcmp(&p,&previous,sizeof(p)));
    assert(!bp_select(&h,PAGES,128,1,&p) && !memcmp(&p,&previous,sizeof(p)));

    memset(map,0,sizeof(map));
    desc(0,7,0,18*MIB/BP_PAGE,8);
    desc(1,7,1023*MIB,4*MIB/BP_PAGE,8);
    assert(bp_select(&h,3*MIB/BP_PAGE,0,0,&p) && p.used==2 &&
           bp_address(&p,0,0)==16*MIB && bp_address(&p,3*MIB/BP_PAGE-1,0)==1024*MIB-BP_PAGE);
    assert(!bp_select(&h,3*MIB/BP_PAGE+1,0,0,&p));

    memset(map,0,sizeof(map));
    desc(0,7,32*MIB,32*MIB/BP_PAGE,8);
    assert(bp_select(&h,PAGES,256,16,&p) && p.used==20);
    for(unsigned j=1;j<p.used;j++) {
        uint64_t hole=p.span[j-1].base+256*BP_PAGE;
        assert(p.span[j].base==hole+16*BP_PAGE && !bp_index(&p,hole,&index));
    }
    /* An integration sizing envelope, not the present pool size:
       5,120 arena + 1,311 Luau fixed (4 MiB ELF maximum) + 45 codec +
       28 for two broker jobs + 5 NVMe + 16 recovery. The exact
       production counts are established when each consumer is wired. */
    enum { proposed=5120+1311+45+28+5+16 };
    assert(bp_select(&h,proposed,256,16,&p) && p.pages==proposed && p.used==26);
    for(unsigned i=0;i<proposed;i++) {
        unsigned back=UINT32_MAX;
        const uint64_t expected=32*MIB+(uint64_t)(i+(i/256)*16)*BP_PAGE;
        assert(bp_address(&p,i,0)==expected && bp_index(&p,expected,&back) && back==i);
    }
    assert(!bp_address(&p,proposed,0));
    puts("Backing spans host: proposed 6525-frame envelope fits 26 gapped spans PASS");
    puts("Backing spans host: 5120 address round trips; disjoint descriptors, clipping, overlap and atomic refusal PASS");
    return 0;
}
