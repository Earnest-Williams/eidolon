#include "object_store.h"
#include "hash.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t image[500][ES_SECTOR];
static unsigned written;
static int r(void *ctx,uint64_t lba,uint8_t *p) {
    (void)ctx;
    assert(lba<500);
    memcpy(p,image[lba],ES_SECTOR); return 1;
}
static int w(void *ctx,uint64_t lba,const uint8_t *p) {
    (void)ctx;
    assert(lba<ES_MAX*ES_EXTENT);
    memcpy(image[ES_SLOT+lba],p,ES_SECTOR); ++written; return 1;
}
static uint32_t seed=0x24689142;
static uint32_t draw(void) { seed^=seed<<13; seed^=seed>>17; return seed^=seed<<5; }

int main(void) {
    uint8_t raw[ES_MANIFEST]={0};
    memcpy(raw,"EIDOBJ01",8); raw[8]=1;
    memcpy(raw+16,"apps/hello.eidb",15);
    raw[16+24]=0x35; raw[16+25]=0x04; /* 1077 bytes across three sectors */
    uint8_t original[1077];
    for (unsigned i=0;i<sizeof(original);++i) {
        original[i]=(uint8_t)draw();
        image[ES_IMPORT+i/ES_SECTOR][i%ES_SECTOR]=original[i];
    }
    tw_hash(original,sizeof(original),raw+16+32);
    struct es_disk disk={0,r,w};
    struct es_manifest m;
    assert(es_decode(raw,&m) && es_verify(&disk,ES_IMPORT,&m));
    assert(es_copy(&disk,&m) && written==3 && es_verify(&disk,ES_SLOT,&m));
    const uint8_t *p;
    unsigned n;
    assert(es_open(&disk,ES_SLOT,&m,"apps/hello.eidb",&p,&n) && n==sizeof(original));
    assert(memcmp(p,original,n)==0);
    assert(!es_open(&disk,ES_SLOT,&m,"apps/hello",&p,&n));
    image[ES_SLOT+2][n%ES_SECTOR]^=1;
    assert(!es_verify(&disk,ES_SLOT,&m)); /* noncanonical unused tail */
    image[ES_SLOT+2][n%ES_SECTOR]^=1;
    image[ES_SLOT+1][0]^=1;
    assert(!es_open(&disk,ES_SLOT,&m,"apps/hello.eidb",&p,&n));
    unsigned accepted=0;
    for (unsigned i=0;i<100000;++i) {
        uint8_t mutated[ES_MANIFEST]; memcpy(mutated,raw,sizeof(mutated));
        for (unsigned j=0;j<1+i%5;++j) mutated[draw()%sizeof(mutated)]^=(uint8_t)(1u<<(draw()%8));
        if (es_decode(mutated,&m)) {
            assert(m.count && m.count<=ES_MAX);
            for (unsigned j=0;j<m.count;++j) {
                assert(m.entry[j].size && m.entry[j].size<=ES_BYTES);
                assert(memchr(m.entry[j].name,0,sizeof(m.entry[j].name)));
            }
            ++accepted;
        }
    }
    printf("100000 manifest mutations, %u structurally accepted; copy/open and corruption verified\n",accepted);
}
