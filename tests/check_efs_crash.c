/* EidolonFS crash area (EFS_FEATURE_CRASH): reserved raw blocks that the
 * filesystem never allocates, enabled in place only when nothing retained
 * owns them, with pins kept where they were. */
#include "efs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { N=100, PINNED=160 };
static uint8_t disk[PINNED][EFS_BLOCK];
static efs f;
static int rd(void *,uint64_t,void *);
static int wr(void *,uint64_t,const void *);
static int flush(void *ctx) { (void)ctx; return 1; }
static efs_device dev={0,N,rd,wr,flush};
static void put(uint8_t *d,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) d[i]=(uint8_t)(x>>(8*i));
}
static void seal(uint8_t *d) { put(d+4092,4,efs_crc(d,4092)); }
static int rd(void *ctx,uint64_t n,void *p) { (void)ctx; assert(n<dev.blocks); memcpy(p,disk[n],EFS_BLOCK); return 1; }
static int wr(void *ctx,uint64_t n,const void *p) { (void)ctx; assert(n<dev.blocks); memcpy(disk[n],p,EFS_BLOCK); return 1; }

static void format(uint64_t incompat,uint64_t blocks) {
    dev.blocks=blocks;
    memset(disk,0,sizeof(disk));
    memcpy(disk[0],"EIDFS003",8);
    put(disk[0]+8,4,3); disk[0][64]=0x46; put(disk[0]+12,4,EFS_BLOCK); put(disk[0]+16,8,blocks);
    put(disk[0]+24,8,1); put(disk[0]+32,8,1); put(disk[0]+56,8,incompat); seal(disk[0]);
    memcpy(disk[1],"EFSROOT3",8); put(disk[1]+8,8,1); put(disk[1]+32,8,2); seal(disk[1]);
    assert(efs_mount(&f,dev)==EFS_OK);
}
static void commit_file(const char *path,size_t bytes) {
    static uint8_t data[EFS_BLOCK*N];
    memset(data,0x5a,bytes);
    assert(!efs_begin(&f,"/"));
    efs_rc rc=efs_create(&f,path,EFS_FILE);
    assert(!rc || rc==EFS_EXISTS);
    assert(!efs_replace(&f,path,data,bytes) && !efs_commit(&f,0,0));
}
static void commit_unlink(const char *path) {
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,path) && !efs_commit(&f,0,0));
}
static efs_rc enable(void) {
    assert(!efs_begin(&f,"/"));
    efs_rc rc=efs_crash_enable(&f);
    if(!rc) rc=efs_commit(&f,0,0);
    else efs_discard(&f);
    return rc;
}

static int test_entropy(void *ctx, uint8_t out[16]) {
    (void)ctx;
    memset(out, 0x73, 16); /* this fixture performs one recovery */
    return 1;
}

int main(void) {
    uint64_t base,count;
    /* Without the feature there is no area. */
    format(0,N);
    assert(efs_crash_area(&f,&base,&count)==EFS_UNSUPPORTED);
    /* A file reaching into the would-be area blocks enabling, and so does
       the older bank that still holds it after an unlink. */
    commit_file("/pad",(size_t)30*EFS_BLOCK);
    commit_file("/big",(size_t)40*EFS_BLOCK);
    assert(enable()==EFS_LIMIT);
    commit_unlink("/big");
    assert(enable()==EFS_LIMIT);
    /* Once neither bank holds it, a small file lands at the start. */
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/d",EFS_DIR) && !efs_commit(&f,0,0));
    commit_file("/small",EFS_BLOCK);
    /* Enabling must be the draft's only change, at root scope. */
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/other",EFS_FILE));
    assert(efs_crash_enable(&f)==EFS_STATE);
    efs_discard(&f);
    assert(!efs_begin(&f,"/d") && efs_crash_enable(&f)==EFS_DENIED);
    efs_discard(&f);
    assert(enable()==EFS_OK);
    assert(!efs_crash_area(&f,&base,&count) && base==N-1-EFS_CRASH_BLOCKS && count==EFS_CRASH_BLOCKS);
    assert(enable()==EFS_OK); /* already enabled: a no-op draft */
    commit_unlink("/pad");
    /* Raw bytes in the area survive filling the volume and remounting. */
    for(uint64_t b=base;b<base+count;b++) memset(disk[b],(int)(0xc0+b-base),EFS_BLOCK);
    assert(efs_mount(&f,dev)==EFS_OK);
    assert(!efs_crash_area(&f,&base,&count) && base==N-1-EFS_CRASH_BLOCKS);
    unsigned files=0;
    for(;;) {
        char path[16];
        snprintf(path,sizeof(path),"/f%u",files);
        assert(!efs_begin(&f,"/"));
        static uint8_t page[EFS_BLOCK*8];
        memset(page,0x11,sizeof(page));
        if(efs_create(&f,path,EFS_FILE) || efs_replace(&f,path,page,sizeof(page)) ||
           efs_commit(&f,0,0)) { efs_discard(&f); break; }
        ++files;
    }
    assert(files>5);
    for(uint64_t b=base;b<base+count;b++)
        for(unsigned i=0;i<EFS_BLOCK;i++) assert(disk[b][i]==(uint8_t)(0xc0+b-base));
    assert(efs_mount(&f,dev)==EFS_OK);

    /* An abandoned enable reserves nothing, however often it is retried. */
    format(0,N);
    const uint64_t plain=f.data_end;
    for(unsigned i=0;i<3;i++) {
        assert(!efs_begin(&f,"/") && !efs_crash_enable(&f) && f.data_end==plain-EFS_CRASH_BLOCKS);
        efs_discard(&f);
        assert(f.data_end==plain && efs_crash_area(&f,&base,&count)==EFS_UNSUPPORTED);
    }
    assert(enable()==EFS_OK && f.data_end==plain-EFS_CRASH_BLOCKS);
    assert(!efs_begin(&f,"/") && f.data_end==plain-EFS_CRASH_BLOCKS);
    efs_discard(&f);
    assert(efs_mount(&f,dev)==EFS_OK && f.data_end==plain-EFS_CRASH_BLOCKS);

    /* Recovery keeps a reservation it cannot rule out: damage the first
       tree with the area, and the older tree that mounts in its place
       still reserves it, then publishes it again with its next commit. */
    format(0,N);
    commit_file("/a",EFS_BLOCK);
    assert(enable()==EFS_OK);
    const unsigned enabled_bank=f.active;
    disk[1+enabled_bank][300]^=1;      /* that root fails its checksum */
    assert(efs_mount(&f,dev)==EFS_OK && f.active!=enabled_bank);
    assert(!(f.roots[f.active].incompat&EFS_FEATURE_CRASH) && f.crash_reserved);
    assert(efs_crash_area(&f,&base,&count)==EFS_UNSUPPORTED);
    base=N-1-EFS_CRASH_BLOCKS; count=EFS_CRASH_BLOCKS;
    assert(f.data_end==base);
    efs_set_entropy(&f,test_entropy,0);
    for(uint64_t b=base;b<base+count;b++) memset(disk[b],0xd7,EFS_BLOCK);
    for(unsigned i=0;;i++) {
        char path[16];
        snprintf(path,sizeof(path),"/r%u",i);
        static uint8_t page[EFS_BLOCK*8];
        assert(!efs_begin(&f,"/"));
        if(efs_create(&f,path,EFS_FILE) || efs_replace(&f,path,page,sizeof(page)) ||
           efs_commit(&f,0,0)) { efs_discard(&f); break; }
    }
    for(uint64_t b=base;b<base+count;b++)
        for(unsigned i=0;i<EFS_BLOCK;i++) assert(disk[b][i]==0xd7);
    assert(efs_mount(&f,dev)==EFS_OK && (f.roots[f.active].incompat&EFS_FEATURE_CRASH));
    assert(!efs_crash_area(&f,&base,&count) && base==N-1-EFS_CRASH_BLOCKS);

    /* With pins: the area sits below them, and pins stay where they were. */
    format(EFS_FEATURE_PINS,PINNED);
    commit_file("/kept",EFS_BLOCK*2);
    efs_pin pin;
    assert(!efs_pin_current(&f,&pin,0,0) && efs_has_pin(&f,pin.gen));
    assert(enable()==EFS_OK);
    assert(efs_mount(&f,dev)==EFS_OK);
    assert(efs_has_pin(&f,pin.gen));
    assert(!efs_crash_area(&f,&base,&count) && base==PINNED-1-EFS_PIN_SPAN-EFS_CRASH_BLOCKS);
    /* Losing the feature is refused: clear the bit from the newer
       superblock while the older keeps it. */
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/later",EFS_FILE) && !efs_commit(&f,0,0));
    const unsigned newer=f.active?(unsigned)PINNED-1:0;
    put(disk[newer]+56,8,EFS_FEATURE_PINS); seal(disk[newer]);
    assert(efs_mount(&f,dev)==EFS_FORMAT);
    puts("EidolonFS crash area: reserved, enabled only when free, survives allocation, pins kept PASS");
    puts("EidolonFS crash area: follows committed state; kept through recovery of a damaged first root PASS");
    return 0;
}
