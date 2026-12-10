/* EidolonFS at the scale of a source tree, on a file-backed device:
 *  - a volume holds EFS_ENTRIES bindings and refuses one more;
 *  - in a 10,000-file volume, a publication that changes one file writes
 *    metadata in proportion to the tree's depth, not its size;
 *  - a 256 MiB file streams in and reads back after a cold mount. */
#define _POSIX_C_SOURCE 200809L
#include "efs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static efs f;
static int fd=-1;
static uint64_t blocks, writes, metadata_writes;
static const unsigned tree_base[EFS_TREES]={0,EFS_BIND_LEAVES,EFS_BIND_LEAVES+EFS_OBJECT_LEAVES};
static uint8_t chunk[1<<20], back[1<<20];

static void put(uint8_t *d,unsigned n,uint64_t x) { for(unsigned i=0;i<n;i++) d[i]=(uint8_t)(x>>(8*i)); }
static uint64_t get(const uint8_t *d,unsigned n) {
    uint64_t x=0;
    for(unsigned i=0;i<n;i++) x|=(uint64_t)d[i]<<(8*i);
    return x;
}
static void seal(uint8_t *d) { put(d+4092,4,efs_crc(d,4092)); }
static int rd(void *c,uint64_t n,void *p) {
    (void)c; assert(n<blocks);
    return pread(fd,p,EFS_BLOCK,(off_t)(n*EFS_BLOCK))==EFS_BLOCK;
}
static int is_metadata(const void *p) {
    const uint8_t *b=p;
    return !memcmp(b,"EFSINDX3",8) || !memcmp(b,"EFSBIND3",8) || !memcmp(b,"EFSOBJS3",8) ||
           !memcmp(b,"EFSRUNS3",8) || !memcmp(b,"EFSROOT3",8);
}
static int wr(void *c,uint64_t n,const void *p) {
    (void)c; assert(n<blocks);
    ++writes; metadata_writes+=is_metadata(p);
    return pwrite(fd,p,EFS_BLOCK,(off_t)(n*EFS_BLOCK))==EFS_BLOCK;
}
static int fl(void *c) { (void)c; return 1; }
static uint32_t rng=0x5ca1e;
static int ent(void *c,uint8_t id[16]) {
    (void)c;
    for(int i=0;i<16;i++) { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; id[i]=(uint8_t)rng; }
    return 1;
}
static efs_device device(void) { return (efs_device){0,blocks,rd,wr,fl}; }
static void mount(void) {
    assert(efs_mount(&f,device())==EFS_OK);
    efs_set_entropy(&f,ent,0);
}
static void format(uint64_t n) {
    char path[]="/tmp/eidolon-efs-scale-XXXXXX";
    if(fd>=0) close(fd);
    fd=mkstemp(path);
    assert(fd>=0 && !unlink(path) && !ftruncate(fd,(off_t)(n*EFS_BLOCK)));
    blocks=n;
    uint8_t b[EFS_BLOCK]={0};
    memcpy(b,"EIDFS003",8); put(b+8,4,3); put(b+12,4,EFS_BLOCK); put(b+16,8,n);
    put(b+24,8,1); put(b+32,8,1); b[64]=0x51; seal(b);
    assert(pwrite(fd,b,EFS_BLOCK,0)==EFS_BLOCK);
    memset(b,0,sizeof(b));
    memcpy(b,"EFSROOT3",8); put(b+8,8,1); put(b+32,8,2); seal(b);
    assert(pwrite(fd,b,EFS_BLOCK,EFS_BLOCK)==EFS_BLOCK);
    mount();
}
static unsigned tree_blocks(const efs_root *r) {
    unsigned n=1;
    for(unsigned t=0;t<EFS_TREES;t++) n+=r->layout.nindex[t]+r->layout.nleaf[t];
    return n;
}
static void name(char *out,size_t n,const char *dir,unsigned i) {
    assert(snprintf(out,n,"%s/f%05u",dir,i)>0);
}

static void capacity(void) {
    format(4096);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/work",EFS_DIR) && !efs_create(&f,"/work/f00000",EFS_FILE) &&
           !efs_write(&f,"/work/f00000",0,"proof",5));
    for(unsigned i=1;i<EFS_ENTRIES-1;i++) {
        char path[32];
        name(path,sizeof(path),"/work",i);
        assert(!efs_link(&f,"/work/f00000",path));
    }
    assert(f.overlay.n==EFS_ENTRIES);
    assert(efs_link(&f,"/work/f00000","/work/overflow")==EFS_LIMIT && f.diag.reason==EFS_DIAG_ENTRIES);
    assert(efs_create(&f,"/work/overflow",EFS_FILE)==EFS_LIMIT);
    assert(!efs_commit(&f,0,0));
    mount();
    const efs_root *r=&f.roots[f.active];
    assert(r->n==EFS_ENTRIES && r->nobj==2 && r->nrun==1);
    efs_oid id,each;
    assert(!efs_identity(&f,0,0,"/work/f00000",&id));
    for(unsigned i=0;i<EFS_ENTRIES-1;i++) {
        char path[32];
        name(path,sizeof(path),"/work",i);
        assert(!efs_identity(&f,0,0,path,&each) && !memcmp(each.bytes,id.bytes,16));
    }
    size_t got;
    assert(!efs_read(&f,0,"/work/f16382",0,back,5,&got) && got==5 && !memcmp(back,"proof",5));
    /* A second record for one object is refused, even checksum-valid. */
    uint8_t b[EFS_BLOCK];
    const efs_ptr *index=&r->layout.index[1][0], *leaf=&r->layout.leaf[tree_base[1]];
    const uint64_t root_at=1+f.active;
    assert(rd(0,leaf->block,b) && get(b+16,4)==2);
    put(b+32+64,8,get(b+32,8)); seal(b);
    assert(pwrite(fd,b,EFS_BLOCK,(off_t)(leaf->block*EFS_BLOCK))==EFS_BLOCK);
    const uint32_t leaf_crc=(uint32_t)get(b+4092,4);
    assert(rd(0,index->block,b));
    put(b+32+8,4,leaf_crc); seal(b);
    assert(pwrite(fd,b,EFS_BLOCK,(off_t)(index->block*EFS_BLOCK))==EFS_BLOCK);
    const uint32_t index_crc=(uint32_t)get(b+4092,4);
    assert(rd(0,root_at,b));
    put(b+144+16*r->layout.nindex[0]+8,4,index_crc); seal(b);
    assert(pwrite(fd,b,EFS_BLOCK,(off_t)(root_at*EFS_BLOCK))==EFS_BLOCK);
    assert(efs_mount(&f,device())==EFS_OK && efs_generation(&f)==1);
    puts("EFS scale: 16,384 bindings in one volume, the next refused, a duplicate object record rejected PASS");
}

static void depth(void) {
    enum { FILES=10000 };
    format(16384);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) && !efs_create(&f,"/src",EFS_DIR));
    for(unsigned i=0;i<FILES;i++) {
        char path[32];
        name(path,sizeof(path),"/src",i);
        if(i && !(i%EFS_RAM_PAGES)) assert(!efs_commit(&f,0,0) && !efs_begin(&f,"/"));
        assert(!efs_create(&f,path,EFS_FILE) && !efs_write(&f,path,0,path,strlen(path)));
    }
    assert(!efs_commit(&f,0,0));
    mount();
    const unsigned size=tree_blocks(&f.roots[f.active]);
    unsigned worst=0;
    /* Change one file's contents, add a file and remove one, each in its
       own publication, in the middle of the namespace. */
    const char *steps[]={"write","create","unlink","rename"};
    for(unsigned s=0;s<4;s++) {
        assert(!efs_begin(&f,"/"));
        if(s==0) assert(!efs_write(&f,"/src/f05000",0,"changed",7));
        if(s==1) assert(!efs_create(&f,"/src/f05000a",EFS_FILE) && !efs_write(&f,"/src/f05000a",0,"new",3));
        if(s==2) assert(!efs_unlink(&f,"/src/f04000"));
        if(s==3) assert(!efs_rename(&f,"/src/f03000","/src/f03000-moved"));
        writes=metadata_writes=0;
        assert(!efs_commit(&f,0,0));
        printf("EFS scale: %s in a %u-file volume wrote %llu metadata blocks of %u (%llu writes in all)\n",
               steps[s],FILES,(unsigned long long)metadata_writes,size,(unsigned long long)writes);
        if(metadata_writes>worst) worst=(unsigned)metadata_writes;
    }
    /* Root header, and per tree at most a split leaf pair and its index. */
    assert(worst<=1+EFS_TREES*3 && size>20*worst);
    mount();
    size_t got;
    assert(!efs_read(&f,0,"/src/f05000",0,back,7,&got) && got==7 && !memcmp(back,"changed",7));
    assert(!efs_read(&f,0,"/src/f05000a",0,back,3,&got) && got==3 && !memcmp(back,"new",3));
    efs_info info;
    assert(efs_stat(&f,0,0,"/src/f04000",&info)==EFS_MISSING);
    assert(!efs_read(&f,0,"/src/f03000-moved",0,back,11,&got) && got==11 && !memcmp(back,"/src/f03000",11));
    assert(!efs_read(&f,0,"/src/f09999",0,back,11,&got) && got==11 && !memcmp(back,"/src/f09999",11));
    printf("EFS scale: one-file publications in a %u-file volume write at most %u of %u metadata blocks PASS\n",
           FILES,worst,size);
}

static void fill(uint8_t *p,uint64_t at,size_t n) {
    for(size_t i=0;i<n;i+=8) {
        const uint64_t v=(at+i)*0x9e3779b97f4a7c15ull;
        memcpy(p+i,&v,8);
    }
}
static void stream(void) {
    const uint64_t size=(uint64_t)256<<20;
    format(size/EFS_BLOCK+1024);
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/model.bin",EFS_FILE));
    assert(!efs_stream_begin(&f,"/model.bin",size));
    for(uint64_t at=0;at<size;at+=sizeof(chunk)) {
        fill(chunk,at,sizeof(chunk));
        assert(!efs_stream_push(&f,chunk,sizeof(chunk)));
    }
    assert(!efs_stream_finish(&f) && !efs_commit(&f,0,0));
    mount();
    efs_info info;
    assert(!efs_stat(&f,0,0,"/model.bin",&info) && info.size==size);
    for(uint64_t at=0;at<size;at+=sizeof(back)) {
        size_t got;
        assert(!efs_read(&f,0,"/model.bin",at,back,sizeof(back),&got) && got==sizeof(back));
        fill(chunk,at,sizeof(chunk));
        assert(!memcmp(chunk,back,sizeof(back)));
    }
    /* The stream is bounded by the volume, not by a fixed limit. */
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/too-big",EFS_FILE));
    assert(efs_stream_begin(&f,"/too-big",size)==EFS_LIMIT && f.diag.reason==EFS_DIAG_SPACE);
    efs_discard(&f);
    puts("EFS scale: a 256 MiB file streams in and reads back after a cold mount PASS");
}

int main(void) {
    capacity();
    depth();
    stream();
    return 0;
}
