/* Model a volatile write-back device with flush fences and torn durable blocks. */
#define _POSIX_C_SOURCE 200809L
#include "efs.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>

enum { N=680 };
static uint8_t persist[N][EFS_BLOCK], volatile_disk[N][EFS_BLOCK], golden[N][EFS_BLOCK];
static uint8_t body[3*EFS_BLOCK], scratch[3*EFS_BLOCK];
static efs f;
static unsigned operation,fail_at,style,reads;
static void put(uint8_t *d,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) d[i]=(uint8_t)(x>>(8*i));
}
static void seal(uint8_t *d) { put(d+4092,4,efs_crc(d,4092)); }
static uint64_t get64(const uint8_t *d) {
    uint64_t x=0;
    for(unsigned i=0;i<8;i++) x|=(uint64_t)d[i]<<(8*i);
    return x;
}
static int rd(void *ctx,uint64_t n,void *p) {
    (void)ctx; assert(n<N); ++reads; memcpy(p,volatile_disk[n],EFS_BLOCK); return 1;
}
static int wr(void *ctx,uint64_t n,const void *p) {
    (void)ctx; assert(n<N);
    if(++operation==fail_at) {
        if(style) memcpy(persist[n],p,512);
        return 0;
    }
    memcpy(volatile_disk[n],p,EFS_BLOCK);
    if(style==2) memcpy(persist[n],p,EFS_BLOCK); /* ordered write-through */
    return 1;
}
static int flush(void *ctx) {
    (void)ctx;
    if(++operation==fail_at && style!=2) return 0;
    memcpy(persist,volatile_disk,sizeof(persist));
    return operation!=fail_at;
}
static efs_device dev={0,N,rd,wr,flush};
/* Host fixture uses the kernel CSPRNG, not the volume or fuzz-test PRNG. */
static int host_entropy(void *ctx,uint8_t id[16]) {
    (void)ctx;
    for(size_t n=0;n<16;) {
        ssize_t got=getrandom(id+n,16-n,0);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return 0;
        n+=(size_t)got;
    }
    return 1;
}
static int oid_eq(efs_oid a,efs_oid b) { return !memcmp(a.bytes,b.bytes,sizeof(a.bytes)); }
/* EidolonFS v3 layout, as the tests address it directly. */
enum { R_NEXT=32, R_ROOT_OID=40, R_PUBLISHED=56, R_LINEAGE=64, R_LINEAGE_SINCE=80,
       R_COUNTS=128, R_PTRS=144, OBJECT_RECORD=64, RUN_RECORD=24 };
static const unsigned tree_base[EFS_TREES]={0,EFS_BIND_LEAVES,EFS_BIND_LEAVES+EFS_OBJECT_LEAVES};
static uint32_t get32(const uint8_t *d) { return (uint32_t)get64(d); }
static unsigned root_block(unsigned slot) { return 1+slot; }
/* The mounted root is held in full, the other as its header. */
static efs_head *root_in(unsigned slot) { return slot==f.active?(efs_head *)&f.cur:&f.prev; }
static uint64_t leaf_block(unsigned slot,unsigned tree,unsigned i) {
    assert(i<root_in(slot)->layout.nleaf[tree]);
    return root_in(slot)->layout.leaf[tree_base[tree]+i].block;
}
/* After editing leaf i of a tree in image d, seal it and repair the
   checksums above it, so only the content is wrong. */
static void reseal_leaf(uint8_t d[][EFS_BLOCK],unsigned slot,unsigned tree,unsigned i) {
    const efs_head *r=root_in(slot);
    const uint64_t leaf=leaf_block(slot,tree,i);
    seal(d[leaf]);
    unsigned at=0,first=0;
    for(unsigned t=0;t<tree;t++) at+=r->layout.nindex[t];
    for(unsigned b=0;b<r->layout.nindex[tree];b++,at++) {
        unsigned kids=0,sum=0;
        while(sum<r->layout.index[tree][b].count) sum+=r->layout.leaf[tree_base[tree]+first+kids++].count;
        if(i<first+kids) {
            uint8_t *index=d[r->layout.index[tree][b].block];
            put(index+32+16*(i-first)+8,4,get32(d[leaf]+4092)); seal(index);
            uint8_t *root=d[root_block(slot)];
            put(root+R_PTRS+16*at+8,4,get32(index+4092)); seal(root);
            return;
        }
        first+=kids;
    }
    abort();
}
/* An unused block for a private copy: zero in the image and owned by no
   mounted root. */
static uint64_t spare_block(uint8_t d[][EFS_BLOCK]) {
    for(uint64_t b=f.data_end;b-->EFS_FIRST_DATA;) {
        int zeroed=1;
        for(unsigned i=0;i<EFS_BLOCK && zeroed;i++) zeroed=!d[b][i];
        if(zeroed) { d[b][0]=0xa5; return b; }
    }
    abort();
}
/* Copy leaf i of a tree, and the index block above it, to blocks only this
   root names, so editing it cannot touch another generation. Return it. */
static uint8_t *private_leaf(uint8_t d[][EFS_BLOCK],unsigned slot,unsigned tree,unsigned i) {
    efs_head *r=root_in(slot);
    unsigned at=0,first=0;
    for(unsigned t=0;t<tree;t++) at+=r->layout.nindex[t];
    for(unsigned b=0;b<r->layout.nindex[tree];b++,at++) {
        unsigned kids=0,sum=0;
        while(sum<r->layout.index[tree][b].count) sum+=r->layout.leaf[tree_base[tree]+first+kids++].count;
        if(i<first+kids) {
            efs_ptr *ip=&r->layout.index[tree][b], *lp=&r->layout.leaf[tree_base[tree]+i];
            const uint64_t index=spare_block(d), leaf=spare_block(d);
            memcpy(d[index],d[ip->block],EFS_BLOCK); memcpy(d[leaf],d[lp->block],EFS_BLOCK);
            ip->block=index; lp->block=leaf;
            put(d[index]+32+16*(i-first),8,leaf);
            put(d[root_block(slot)]+R_PTRS+16*at,8,index);
            return d[leaf];
        }
        first+=kids;
    }
    abort();
}
/* Leave a root header checksum-valid but its trees unreachable. */
static void break_tree(uint8_t d[][EFS_BLOCK],unsigned slot) {
    uint8_t *root=d[root_block(slot)];
    root[R_PTRS+8]^=1; seal(root);
}
/* Rewrite a random-ID root as a former sequential-ID root. */
static void strip_ids(uint8_t d[][EFS_BLOCK],unsigned slot) {
    for(unsigned i=0;i<root_in(slot)->layout.nleaf[1];i++) {
        uint8_t *leaf=private_leaf(d,slot,1,i);
        for(unsigned k=0;k<get32(leaf+16);k++) memset(leaf+32+OBJECT_RECORD*k+8,0,16);
        reseal_leaf(d,slot,1,i);
    }
    uint8_t *root=d[root_block(slot)], *super=d[slot?N-1:0];
    put(super+56,8,EFS_FEATURE_NAMESPACE); seal(super);
    put(root+28,4,EFS_NS_SEQUENTIAL); memset(root+R_ROOT_OID,0,16); seal(root);
}

static void restart(void) {
    memcpy(volatile_disk,persist,sizeof(persist));
    operation=fail_at=style=0;
    assert(efs_mount(&f,dev)==EFS_OK);
    efs_set_entropy(&f,host_entropy,0);
    operation=0; /* mount fence is not a commit operation */
}
static void format(void) {
    memset(persist,0,sizeof(persist));
    memcpy(persist[0],"EIDFS003",8);
    put(persist[0]+8,4,3); persist[0][64]=0x35; put(persist[0]+12,4,EFS_BLOCK); put(persist[0]+16,8,N);
    put(persist[0]+24,8,1); put(persist[0]+32,8,1); seal(persist[0]);
    memcpy(persist[1],"EFSROOT3",8); put(persist[1]+8,8,1); put(persist[1]+R_NEXT,8,2); seal(persist[1]);
    restart();
}
static void seeded(void) {
    format();
    assert(!efs_begin(&f,"/"));
    assert(!efs_create(&f,"/work",EFS_DIR));
    assert(!efs_create(&f,"/work-tag",EFS_DIR));
    assert(!efs_create(&f,"/work/model",EFS_FILE));
    for(unsigned i=0;i<sizeof(body);i++) body[i]=(uint8_t)(i^(i>>7));
    assert(!efs_write(&f,"/work/model",0,body,sizeof(body)));
    assert(!efs_commit(&f,0,0));
    assert(efs_generation(&f)==2);
    memcpy(golden,persist,sizeof(golden));
}
static void edit(void) {
    assert(!efs_begin(&f,"/work"));
    assert(efs_create(&f,"/work-tag/escape",EFS_FILE)==EFS_PATH_ERROR);
    assert(efs_create(&f,"/work/model/child",EFS_FILE)==EFS_MISSING);
    assert(efs_create(&f,"/work//child",EFS_FILE)==EFS_PATH_ERROR);
    assert(efs_unlink(&f,"/work")==EFS_STATE);
    assert(!efs_create(&f,"/work/new",EFS_FILE));
    assert(!efs_write(&f,"/work/new",3*EFS_BLOCK+12,"X",1));
    assert(!efs_write(&f,"/work/model",EFS_BLOCK-2,"new!",4));
}
static void check(unsigned newer) {
    size_t n;
    assert(!efs_read(&f,0,"/work/model",0,scratch,sizeof(scratch),&n) && n==sizeof(scratch));
    for(unsigned j=0;j<n;j++) {
        unsigned i=j-(EFS_BLOCK-2);
        assert(scratch[j]==(newer && i<4?(unsigned)"new!"[i]:body[j]));
    }
    efs_rc rc=efs_read(&f,0,"/work/new",3*EFS_BLOCK,scratch,sizeof(scratch),&n);
    if(newer) {
        assert(!rc && n==13 && scratch[12]=='X');
        for(unsigned i=0;i<12;i++) assert(scratch[i]==0);
    } else assert(rc==EFS_MISSING);
}
static uint32_t rng=0xE1477;
static uint32_t random_word(void) {
    rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng;
}
static void malformed(void) {
    const unsigned slot=f.active;
    const uint64_t leaf=leaf_block(slot,0,0);
    uint8_t image[EFS_BLOCK];
    memcpy(image,golden[leaf],sizeof(image));
    for(unsigned i=0;i<18000;i++) {
        memcpy(volatile_disk[leaf],image,sizeof(image));
        unsigned off=random_word()%4092; uint8_t mask=(uint8_t)(random_word()|1);
        volatile_disk[leaf][off]^=mask;
        if(i&1) seal(volatile_disk[leaf]);
        unsigned before=reads;
        assert(efs_mount(&f,dev)==EFS_OK);
        assert(efs_generation(&f)==1 || efs_generation(&f)==2);
        assert(reads-before<=12);
        if(!(i&1)) assert(efs_generation(&f)==1);
    }
    /* Valid checksums all the way up, deliberately out-of-range extent. */
    memcpy(volatile_disk[leaf],image,sizeof(image));
    assert(efs_mount(&f,dev)==EFS_OK && efs_generation(&f)==2);
    const uint64_t runs=leaf_block(slot,2,0);
    put(volatile_disk[runs]+32+12,4,UINT32_MAX);
    reseal_leaf(volatile_disk,slot,2,0);
    assert(efs_mount(&f,dev)==EFS_OK && efs_generation(&f)==1);
}
static void fragmentation(void) {
    format();
    static uint8_t batch[60*EFS_BLOCK];
    enum { P=300 };
    memset(batch,0x25,sizeof(batch));
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/fragmented",EFS_FILE));
    for(unsigned i=0;i<P;i+=60) {
        if(i) assert(!efs_begin(&f,"/"));
        assert(!efs_write(&f,"/fragmented",(uint64_t)i*EFS_BLOCK,batch,sizeof(batch)));
        assert(!efs_commit(&f,0,0));
    }
    for(unsigned i=0;i<P;i+=100) {
        assert(!efs_begin(&f,"/"));
        for(unsigned j=i;j<i+100;j+=2) {
            const uint8_t marker=(uint8_t)j;
            assert(!efs_write(&f,"/fragmented",(uint64_t)j*EFS_BLOCK,&marker,1));
        }
        assert(!efs_commit(&f,0,0));
        restart();
    }
    efs_entry_info entry;
    assert(efs_entry(&f,0,0,&entry) && entry.nr>253); /* one file crosses an extent-table page */
    for(unsigned i=0;i<P;i++) {
        size_t got=0;
        assert(!efs_read(&f,0,"/fragmented",(uint64_t)i*EFS_BLOCK,scratch,EFS_BLOCK,&got) &&
               got==EFS_BLOCK && scratch[0]==(i%2?0x25:(uint8_t)i));
        for(unsigned j=1;j<EFS_BLOCK;j++) assert(scratch[j]==0x25);
    }
    printf("EFS fragmentation: %u persisted extents in one file; all %u pages verified\n",
           entry.nr,P);
}
static void replacements(void) {
    seeded(); restart();
    assert(!efs_begin(&f,"/") && !efs_commit(&f,0,0) && operation==0 && efs_generation(&f)==2);
    assert(!efs_checkpoint(&f) && efs_generation(&f)==3);
    assert(!efs_begin(&f,"/work"));
    assert(!efs_replace(&f,"/work/model","xyz",3) && !efs_commit(&f,0,0)); restart();
    size_t got=0;
    assert(!efs_read(&f,0,"/work/model",0,scratch,sizeof(scratch),&got) &&
           got==3 && !memcmp(scratch,"xyz",3));
    assert(!efs_begin(&f,"/work") && !efs_resize(&f,"/work/model",2) &&
           !efs_resize(&f,"/work/model",2*EFS_BLOCK+12));
    assert(!efs_read(&f,1,"/work/model",0,scratch,sizeof(scratch),&got) &&
           got==2*EFS_BLOCK+12 && !memcmp(scratch,"xy",2));
    for(unsigned i=2;i<got;i++) assert(!scratch[i]);
    assert(!efs_commit(&f,0,0)); restart();
    assert(!efs_read(&f,0,"/work/model",0,scratch,sizeof(scratch),&got) && got==2*EFS_BLOCK+12);
    for(unsigned i=2;i<got;i++) assert(!scratch[i]);
    assert(!efs_begin(&f,"/work"));
    assert(efs_replace(&f,"/work/model",scratch,(EFS_RAM_PAGES+1)*EFS_BLOCK)==EFS_LIMIT &&
           f.diag.reason==EFS_DIAG_DRAFT && f.diag.draft_retained && f.diag.required==65);
    efs_discard(&f);
}
static void compatibility(void) {
    format();
    uint8_t id[16]={0x35};
    assert(!efs_mount_expected(&f,dev,id));
    id[0]^=1;
    assert(efs_mount_expected(&f,dev,id)==EFS_FORMAT);
    volatile_disk[0][40]=1; seal(volatile_disk[0]);
    assert(!efs_mount(&f,dev) && !efs_checkpoint(&f));
    assert(persist[N-1][40]==1); /* compatible bits not erased by a writer */
    restart();
    volatile_disk[N-1][48]=1; seal(volatile_disk[N-1]);
    assert(!efs_mount(&f,dev) && f.dev.write==0 && efs_generation(&f)==2);
    assert(!efs_begin(&f,"/") && efs_commit(&f,0,0)==EFS_STATE);
    volatile_disk[N-1][56]=2; seal(volatile_disk[N-1]);
    assert(efs_mount(&f,dev)==EFS_UNSUPPORTED);
    memcpy(volatile_disk[N-1],persist[N-1],EFS_BLOCK);
    volatile_disk[N-1][64]^=1; seal(volatile_disk[N-1]);
    assert(efs_mount(&f,dev)==EFS_FORMAT);
    format();
    memcpy(volatile_disk[0],"EIDFS001",8); seal(volatile_disk[0]);
    assert(efs_mount(&f,dev)==EFS_UNSUPPORTED);
    printf("EFS compatibility: expected UUID, feature classes, conflict, v1 refusal PASS\n");
}
static void reader_lease(void) {
    uint64_t token=0, next=0;
    efs_info info;
    size_t got=0;
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/work",EFS_DIR));
    assert(!efs_create(&f,"/work/gap",EFS_FILE) && !efs_create(&f,"/work/model",EFS_FILE));
    assert(!efs_replace(&f,"/work/gap",body,EFS_BLOCK));
    assert(!efs_replace(&f,"/work/model",body,sizeof(body)) && !efs_commit(&f,0,0));
    assert(!efs_lease_open(&f,"/work/model",&token,&info) && info.size==sizeof(body));
    assert(!efs_lease_open(&f,"/work/gap",&next,&info) && next!=token);
    assert(!efs_lease_close(&f,next));
    assert(!efs_lease_read(&f,token,0,scratch,16,&got) && got==16);
    uint64_t old=efs_generation(&f);
    assert(!efs_begin(&f,"/work") && !efs_unlink(&f,"/work/gap"));
    assert(!efs_replace(&f,"/work/model","new",3) && !efs_commit(&f,0,0));
    assert(!efs_checkpoint(&f));
    assert(efs_read_version(&f,old,"/work/model",0,scratch,1,&got)==EFS_STALE);
    /* A one-block free prefix before the lease cannot fit this stream. */
    assert(!efs_begin(&f,"/work") && !efs_create(&f,"/work/stream",EFS_FILE));
    assert(!efs_stream_begin(&f,"/work/stream",2*EFS_BLOCK));
    for(unsigned i=0;i<f.nlease_runs;i++)
        assert(f.stream.base+2<=f.lease_runs[i].physical ||
               f.lease_runs[i].physical+f.lease_runs[i].count<=f.stream.base);
    memset(scratch,0x94,sizeof(scratch));
    assert(!efs_stream_push(&f,scratch,2*EFS_BLOCK) && !efs_stream_finish(&f));
    assert(!efs_create(&f,"/work/regular",EFS_FILE));
    assert(!efs_replace(&f,"/work/regular",scratch,sizeof(scratch)) && !efs_commit(&f,0,0));
    assert(!efs_lease_read(&f,token,16,scratch+16,sizeof(scratch)-16,&got) &&
           got==sizeof(scratch)-16 && !memcmp(scratch+16,body+16,got));
    assert(!efs_read(&f,0,"/work/model",0,scratch,3,&got) && got==3 && !memcmp(scratch,"new",3));
    assert(!efs_lease_close(&f,token) && efs_lease_close(&f,token)==EFS_STALE);
    assert(efs_lease_read(&f,token,0,scratch,1,&got)==EFS_STALE && !got);
    assert(!efs_lease_open(&f,"/work/model",&next,&info) && token!=next);
    restart();
    assert(efs_lease_read(&f,next,0,scratch,1,&got)==EFS_STALE);
    assert(!efs_lease_open(&f,"/work/model",&token,&info) && token!=next);
    assert(efs_lease_close(&f,next)==EFS_STALE);
    uint64_t snapshot=0;
    assert(!efs_snapshot_open(&f,"/work",&snapshot));
    assert(!efs_begin(&f,"/work") && !efs_replace(&f,"/work/model","x",1));
    fail_at=1;
    assert(efs_commit(&f,0,0)==EFS_IO);
    assert(efs_lease_read(&f,token,0,scratch,1,&got)==EFS_STALE && !got);
    assert(efs_snapshot_read(&f,snapshot,"/work/model",0,scratch,1,&got)==EFS_STALE && !got);
    assert(!f.nlease_runs && !f.leased.gen);
    restart();
    printf("EFS read lease: normal and contiguous allocators, root rotation, close/remount/fault invalidation PASS\n");
}
/* The most blocks a commit could still allocate. */
static unsigned free_blocks(void) {
    unsigned lo=0,hi=(unsigned)f.data_end;
    while(lo<hi) {
        unsigned m=lo+(hi-lo+1)/2;
        if(efs_has_free_data_blocks(&f,m)) lo=m; else hi=m-1;
    }
    return lo;
}
static int names_block(const efs_head *r,uint64_t b) {
    if(!r->gen) return 0;
    for(unsigned t=0;t<EFS_TREES;t++) {
        for(unsigned i=0;i<r->layout.nindex[t];i++) if(r->layout.index[t][i].block==b) return 1;
        for(unsigned i=0;i<r->layout.nleaf[t];i++) if(r->layout.leaf[tree_base[t]+i].block==b) return 1;
    }
    return 0;
}
/* Metadata blocks of a root that no other retained root names. */
static unsigned own_metadata(const efs_head *r) {
    unsigned n=0;
    for(uint64_t b=EFS_FIRST_DATA;b<f.data_end;b++) {
        if(!names_block(r,b) || names_block((const efs_head *)&f.cur,b) || names_block(&f.prev,b)) continue;
        int pinned=0;
        for(unsigned i=0;i<EFS_PIN_COUNT;i++) pinned|=names_block(&f.archived[i],b);
        n+=!pinned;
    }
    return n;
}
static void directory_snapshot(void) {
    uint64_t token=0,next=0;
    efs_info info;
    size_t got=0;
    seeded();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/work-other",EFS_DIR) &&
           !efs_create(&f,"/work-other/private",EFS_FILE) &&
           !efs_replace(&f,"/work-other/private",body,sizeof(body)) && !efs_commit(&f,0,0));
    const uint64_t base=efs_generation(&f);
    const unsigned before=operation;
    assert(!efs_snapshot_open(&f,"/work",&token) && token && operation==before);
    assert(!efs_snapshot_stat(&f,token,"/work",&info) && info.kind==EFS_DIR);
    assert(efs_snapshot_stat(&f,token,"/work-other/private",&info)==EFS_PATH_ERROR);
    assert(efs_snapshot_stat(&f,token,"/work/../work-other/private",&info)==EFS_PATH_ERROR);
    assert(efs_lease_read(&f,token,0,scratch,1,&got)==EFS_STALE && !got);
    assert(!efs_lease_open(&f,"/work/model",&next,&info) && next>token);
    assert(!efs_lease_close(&f,next));
    /* Rotate the original root out, then continuously allocate/reclaim
       blocks. The live view changes; the base bytes remain readable. */
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/work-other/private") && !efs_commit(&f,0,0));
    for(unsigned i=0;i<8;i++) {
        memset(scratch,(int)i,sizeof(scratch));
        assert(!efs_begin(&f,"/work") &&
               !efs_replace(&f,"/work/model",scratch,sizeof(body)) &&
               !efs_commit(&f,0,0));
    }
    assert(efs_read_version(&f,base,"/work/model",0,scratch,1,&got)==EFS_STALE);
    assert(!efs_read(&f,0,"/work/model",0,scratch,1,&got) && got==1 && scratch[0]==7);
    assert(!efs_snapshot_read(&f,token,"/work/model",0,scratch,sizeof(body),&got) &&
           got==sizeof(body) && !memcmp(scratch,body,got));
    /* The snapshot holds exactly the three base pages and the metadata
       blocks only its generation still names (to decode it again); the
       out-of-scope file's old three pages are already allocatable. */
    const unsigned held=free_blocks(), own=own_metadata(&f.leased);
    assert(own);
    assert(!efs_lease_close(&f,token));
    assert(free_blocks()==held+3+own);
    assert(efs_snapshot_read(&f,token,"/work/model",0,scratch,1,&got)==EFS_STALE && !got);
    assert(!efs_lease_open(&f,"/work/model",&next,&info) && next!=token);
    assert(efs_snapshot_stat(&f,next,"/work/model",&info)==EFS_STALE);
    assert(efs_lease_close(&f,token)==EFS_STALE && !efs_lease_close(&f,next));
    assert(!efs_snapshot_open(&f,"/work",&next) && next!=token);
    restart();
    assert(efs_snapshot_stat(&f,next,"/work/model",&info)==EFS_STALE);
    assert(!efs_snapshot_open(&f,"/work",&token) && token!=next);
    assert(!efs_begin(&f,"/work") && !efs_replace(&f,"/work/model","x",1));
    fail_at=1;
    assert(efs_commit(&f,0,0)==EFS_IO);
    assert(efs_snapshot_read(&f,token,"/work/model",0,scratch,1,&got)==EFS_STALE && !got);
    restart();
    puts("EFS directory snapshot: scoped retention across rotation, lease isolation, close and remount PASS");
}
static void warm_recovery(unsigned publication) {
    unsigned cuts=0;
    for(unsigned mode=0;mode<3;mode++) {
        for(unsigned cut=0;cut<=cuts;cut++) {
            memcpy(persist,golden,sizeof(golden)); restart(); edit();
            fail_at=publication;
            assert(efs_commit(&f,0,0)==EFS_IO && !efs_generation(&f));
            /* Do not simulate a power cut: the pending root is still visible
               in the device cache. Fail two recovery fences independently. */
            for(unsigned retry=0;retry<2;retry++) {
                operation=0; fail_at=1;
                assert(efs_mount(&f,dev)==EFS_IO && operation==1 && !efs_generation(&f));
                assert(f.diag.reason==EFS_DIAG_RECOVERY_FENCE && f.diag.must_remount);
                efs_info info;
                assert(efs_stat(&f,0,0,"/work/new",&info)==EFS_STATE);
                assert(efs_begin(&f,"/work")==EFS_STATE && operation==1);
            }
            operation=fail_at=0;
            assert(efs_mount(&f,dev)==EFS_OK && operation==1 && efs_generation(&f)==3);
            check(1);
            if(!cut) {
                restart();
                assert(efs_generation(&f)==3);
                check(1);
            }
            assert(!efs_begin(&f,"/work"));
            assert(!efs_create(&f,"/work/later",EFS_FILE));
            assert(!efs_write(&f,"/work/later",0,"Y",1));
            operation=0; fail_at=cut; style=mode;
            if(cut) {
                assert(efs_commit(&f,0,0)==EFS_IO && operation==cut);
            } else {
                assert(!efs_commit(&f,0,0));
                if(!mode) cuts=operation;
                else assert(cuts==operation);
            }
            restart();
            unsigned gen=(unsigned)efs_generation(&f);
            assert(gen==3 || gen==4);
            check(1);
            size_t n=0;
            int rc=efs_read(&f,0,"/work/later",0,scratch,1,&n);
            assert(gen==3 ? rc==EFS_MISSING : !rc && n==1 && scratch[0]=='Y');
            efs_device read_only=dev;
            read_only.write=0; read_only.flush=0;
            assert(!efs_mount(&f,read_only) && efs_generation(&f)==gen);
            check(1);
            assert(!efs_begin(&f,"/work") && efs_commit(&f,0,0)==EFS_STATE);
        }
    }
    printf("EFS recovery fence: repeated failed mounts, durable warm recovery, %u next-commit cuts, read-only views PASS\n",cuts*3);
}
typedef struct { int fd; unsigned calls; } readonly_image;
static int durable_read(void *ctx,uint64_t block,void *dst) {
    readonly_image *image=ctx;
    assert(block<N);
    ++image->calls;
    return pread(image->fd,dst,EFS_BLOCK,(off_t)(block*EFS_BLOCK))==EFS_BLOCK;
}
static void write_protected_mount(unsigned publication) {
    memcpy(persist,golden,sizeof(golden));
    restart();
    edit();
    /* The new root is visible to the writable adapter, but its final
       flush fails. Neither a failed fence nor removal of the fence
       from a writable adapter may turn it into a usable mount. */
    fail_at=publication;
    assert(efs_commit(&f,0,0)==EFS_IO && !efs_generation(&f));
    assert(memcmp(persist[0],volatile_disk[0],EFS_BLOCK) ||
           memcmp(persist[N-1],volatile_disk[N-1],EFS_BLOCK));
    operation=0; fail_at=1;
    assert(efs_mount(&f,dev)==EFS_IO && operation==1 && !efs_generation(&f));
    assert(f.diag.reason==EFS_DIAG_RECOVERY_FENCE && f.diag.must_remount);
    size_t got=17;
    assert(efs_read(&f,0,"/work/model",0,scratch,1,&got)==EFS_STATE);
    efs_device broken=dev;
    broken.flush=0;
    unsigned seen=reads;
    assert(efs_mount(&f,broken)==EFS_UNSUPPORTED && !efs_generation(&f) &&
           operation==1 && reads==seen);

    /* Snapshot the known-durable image onto an independent file, close
       the only writable descriptor, then present only O_RDONLY access. */
    char path[]="/tmp/eidolon-readonly-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0);
    FILE *out=fdopen(fd,"wb");
    assert(out && fwrite(golden,1,sizeof(golden),out)==sizeof(golden));
    assert(!fflush(out) && !fsync(fd) && !fclose(out));
    readonly_image image={.fd=open(path,O_RDONLY)};
    assert(image.fd>=0 && !unlink(path));
    assert((fcntl(image.fd,F_GETFL)&O_ACCMODE)==O_RDONLY);
    errno=0;
    assert(pwrite(image.fd,"X",1,0)==-1 && errno==EBADF);

    const efs_device ro={&image,N,durable_read,0,0};
    assert(efs_mount(&f,ro)==EFS_OK && efs_generation(&f)==2 && image.calls);
    check(0);
    assert(efs_begin(&f,"/work")==EFS_OK &&
           efs_write(&f,"/work/model",0,"X",1)==EFS_OK &&
           efs_commit(&f,0,0)==EFS_STATE);
    efs_discard(&f);
    assert(efs_checkpoint(&f)==EFS_STATE);
    assert(efs_mount(&f,ro)==EFS_OK && efs_generation(&f)==2 && operation==1);
    check(0);
    for(unsigned i=0;i<N;i++)
        assert(durable_read(&image,i,scratch) && !memcmp(scratch,golden[i],EFS_BLOCK));
    assert(!close(image.fd));
    puts("EFS write protection: durable O_RDONLY image mounts without flush; failed writable fence and writable no-flush adapter refused PASS");
}
static int stop_before_namespace_publish(void *ctx) {
    (void)ctx; return 0;
}
static void namespace_bindings(const char *witness) {
    efs_oid dir, file, other, now;
    uint64_t lease;
    efs_info info;
    efs_pin legacy, archived;
    size_t n;
    format();
    put(persist[0]+56,8,EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE); seal(persist[0]);
    restart();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/work",EFS_DIR) &&
           !efs_create(&f,"/outside",EFS_DIR) && !efs_create(&f,"/work/data",EFS_FILE) &&
           !efs_write(&f,"/work/data",0,"original",8) && !efs_commit(&f,0,0));
    assert(efs_identity(&f,0,0,"/work/data",&file)==EFS_UNSUPPORTED);
    assert(!efs_pin_current(&f,&legacy,0,0));
    assert(!efs_begin(&f,"/work") && efs_namespace_enable(&f)==EFS_DENIED);
    efs_discard(&f);

    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_identity(&f,1,0,"/work/data",&file) &&
           !efs_link(&f,"/work/data","/work/alias"));
    assert(efs_commit(&f,stop_before_namespace_publish,0)==EFS_STOP);
    restart();
    assert(efs_generation(&f)==2 && efs_identity(&f,0,0,"/work/data",&file)==EFS_UNSUPPORTED &&
           efs_stat(&f,0,0,"/work/alias",&info)==EFS_MISSING);
    assert(!efs_lease_open(&f,"/work/data",&lease,&info) && info.size==8);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_identity(&f,1,0,"/work",&dir) && !efs_identity(&f,1,0,"/work/data",&file) &&
           !efs_identity(&f,1,0,"/outside",&other) && !oid_eq(dir,file) && !oid_eq(file,other));
    assert(efs_link(&f,"/work/data","/outside/escape")==EFS_DENIED);
    assert(efs_link(&f,"/work","/again")==EFS_KIND);
    assert(!efs_link(&f,"/work/data","/work/alias") &&
           !efs_write(&f,"/work/alias",0,"updated!",8));
    assert(efs_rename(&f,"/work/alias","/outside/escape")==EFS_DENIED);
    assert(efs_rename(&f,"/work","/work/sub")==EFS_PATH_ERROR);
    assert(efs_rename(&f,"/work","/outside")==EFS_EXISTS);
    assert(!efs_rename(&f,"/work/data","/work/renamed") && !efs_rename(&f,"/work","/moved"));
    assert(!efs_identity(&f,1,0,"/moved",&now) && oid_eq(now,dir));
    assert(!efs_identity(&f,1,0,"/moved/alias",&now) && oid_eq(now,file));
    assert(!efs_identity(&f,1,0,"/moved/renamed",&now) && oid_eq(now,file));
    assert(!efs_read(&f,1,"/moved/renamed",0,scratch,8,&n) && n==8 && !memcmp(scratch,"updated!",8));
    assert(!efs_read(&f,0,"/work/data",0,scratch,8,&n) && n==8 && !memcmp(scratch,"original",8));
    assert(!efs_commit(&f,0,0) && efs_generation(&f)==3);
    assert(!efs_lease_read(&f,lease,0,scratch,8,&n) && n==8 && !memcmp(scratch,"original",8));
    assert(!efs_lease_close(&f,lease));
    restart();
    assert(!efs_identity(&f,0,0,"/moved/alias",&now) && oid_eq(now,file));
    assert(!efs_identity(&f,0,0,"/moved/renamed",&now) && oid_eq(now,file));
    assert(efs_identity(&f,0,legacy.gen,"/work/data",&now)==EFS_UNSUPPORTED);
    /* The archive and the older live bank both describe generation 2.
       Comparing their decoded legacy trees must preserve a genuine pin. */
    assert(f.dev.write && efs_has_pin(&f,legacy.gen));
    assert(!efs_read_pin(&f,&legacy,"/work/data",0,scratch,8,&n) &&
           n==8 && !memcmp(scratch,"original",8));
    assert(!efs_read_version(&f,legacy.gen,"/work/data",0,scratch,8,&n) &&
           n==8 && !memcmp(scratch,"original",8));
    assert(!efs_pin_current(&f,&archived,0,0));
    restart();
    /* The same generation at a different physical metadata base is still
       the same tree. Older pre-activation pins also remain available. */
    assert(f.dev.write && efs_has_pin(&f,archived.gen) && efs_has_pin(&f,legacy.gen));
    assert(!efs_identity(&f,0,archived.gen,"/moved/alias",&now) && oid_eq(now,file));

    assert(!efs_begin(&f,"/moved"));
    assert(efs_link(&f,"/moved/alias","/moved/forbidden")==EFS_DENIED);
    assert(efs_rename(&f,"/moved/alias","/moved/forbidden")==EFS_DENIED);
    assert(!efs_stream_begin(&f,"/moved/alias",7) && efs_stream_push(&f,"stream!",7)==EFS_OK &&
           efs_write(&f,"/moved/renamed",0,"X",1)==EFS_STATE && !efs_stream_finish(&f));
    assert(!efs_read(&f,1,"/moved/renamed",0,scratch,8,&n) && n==7 && !memcmp(scratch,"stream!",7));
    assert(!efs_commit(&f,0,0));
    restart();
    assert(!efs_begin(&f,"/moved") && !efs_unlink(&f,"/moved/alias"));
    assert(!efs_read(&f,1,"/moved/renamed",0,scratch,8,&n) && n==7 && !memcmp(scratch,"stream!",7));
    assert(!efs_unlink(&f,"/moved/renamed") && !efs_create(&f,"/moved/alias",EFS_FILE) &&
           !efs_identity(&f,1,0,"/moved/alias",&now) && !oid_eq(now,file));
    assert(!efs_commit(&f,0,0));
    restart();
    efs_oid fresh;
    assert(!efs_identity(&f,0,0,"/moved/alias",&fresh) && oid_eq(fresh,now));
    assert(!efs_read_pin(&f,&archived,"/moved/alias",0,scratch,8,&n) &&
           n==8 && !memcmp(scratch,"updated!",8));
    assert(!efs_identity(&f,0,archived.gen,"/moved/renamed",&now) && oid_eq(now,file));
    if(witness) {
        FILE *out=fopen(witness,"wb");
        assert(out && fwrite(persist,EFS_BLOCK,N,out)==N && !fclose(out));
    }
    puts("EFS namespace: stable object IDs, same-parent aliases, crash-safe opt-in, scoped access and cold pins PASS");
}

static const char *draft_path(const char *path) {
    for(unsigned i=0;i<f.overlay.n;i++)
        if(!strcmp(f.overlay.bindings[i].path,path)) return f.overlay.bindings[i].path;
    abort();
}
static void namespace_aliased_operands(void) {
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/work",EFS_DIR) &&
           !efs_create(&f,"/work/model",EFS_FILE) &&
           !efs_create(&f,"/zz",EFS_DIR) &&
           !efs_create(&f,"/zz/work",EFS_DIR) &&
           !efs_create(&f,"/zz/work/alias",EFS_FILE) &&
           !efs_create(&f,"/zz/new-root",EFS_FILE));
    /* Insertion moves the record that owns the passed pathname. */
    assert(!efs_link(&f,"/work/model",draft_path("/zz/work/alias")+3));
    assert(!efs_create(&f,draft_path("/zz/new-root")+3,EFS_DIR));
    efs_oid original, alias, dir;
    assert(!efs_identity(&f,1,0,"/work/model",&original));
    /* Both operands point into records, and this move rewrites descendants. */
    assert(!efs_identity(&f,1,0,"/zz/work",&dir));
    assert(!efs_rename(&f,draft_path("/work"),"/moved"));
    const char *source=draft_path("/zz/work");
    assert(!efs_rename(&f,source,source+3));
    assert(!efs_write(&f,"/moved/alias",0,"alias",5) && !efs_commit(&f,0,0));
    restart();
    efs_info info;
    assert(efs_generation(&f)==2);
    assert(!efs_identity(&f,0,0,"/work",&alias) && oid_eq(alias,dir));
    assert(!efs_stat(&f,0,0,"/work/alias",&info) && info.size==0);
    assert(!efs_identity(&f,0,0,"/moved/alias",&alias) && oid_eq(alias,original));
    assert(!efs_stat(&f,0,0,"/moved/model",&info) && info.size==5);
    puts("EFS namespace operands: overlay-backed insertions and subtree renames survive remount PASS");
}
static void namespace_recovery(void) {
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/legacy",EFS_FILE) && !efs_commit(&f,0,0));
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/activation",EFS_FILE) && !efs_commit(&f,0,0));
    /* Even a completely lost activation superblock leaves a namespace tree
       that makes the older legacy generation unsafe for another activation. */
    memcpy(golden,persist,sizeof(golden));
    memset(volatile_disk[0],0,EFS_BLOCK);
    assert(!efs_mount(&f,dev) && efs_generation(&f)==2 && !f.dev.write);
    memcpy(persist,golden,sizeof(persist));
    restart();
    assert(efs_generation(&f)==3 && f.dev.write);
    efs_oid survivor, lost;
    assert(!efs_identity(&f,0,0,"/activation",&survivor));
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/lost",EFS_FILE) &&
           !efs_identity(&f,1,0,"/lost",&lost) && !oid_eq(lost,survivor) && !efs_commit(&f,0,0));
    /* The new bank's valid superblock still witnesses publication, but its
       lost tree can no longer provide a trustworthy allocation watermark. */
    memcpy(golden,persist,sizeof(golden));
    volatile_disk[root_block(1)][0]^=1;
    assert(!efs_mount(&f,dev) && efs_generation(&f)==3 && !f.dev.write);
    assert(!efs_identity(&f,0,0,"/activation",&survivor));
    assert(efs_identity(&f,0,0,"/lost",&lost)==EFS_MISSING);
    assert(efs_checkpoint(&f)==EFS_STATE);
    memcpy(persist,golden,sizeof(persist));
    restart();
    assert(efs_generation(&f)==4 && f.dev.write);
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/unpublished",EFS_FILE));
    assert(efs_commit(&f,stop_before_namespace_publish,0)==EFS_STOP);
    restart();
    /* Here the invalidated tree is known to belong to the older superblock. */
    assert(efs_generation(&f)==4 && f.dev.write && !efs_checkpoint(&f));
    restart();
    assert(efs_generation(&f)==5 && f.dev.write);
    puts("EFS namespace recovery: fallback is readable without reusing IDs; unpublished prepare can resume PASS");
}

/* A torn superblock write during a commit leaves a namespace volume in
   recovery quarantine. Accepting the surviving generation must make it
   writable again with contents and identities intact; an interrupted
   acceptance must leave the quarantine in place. */
static uint8_t saved[N][EFS_BLOCK];
static int stop_accept(void *arg) { (void)arg; return 0; }
static void tear_edit(const char *file,const char *created) {
    assert(!efs_begin(&f,"/") && !efs_write(&f,file,0,"lost!!!!",8) &&
           !efs_create(&f,created,EFS_FILE));
}
static unsigned tear_superblock(const char *file,const char *created) {
    /* Measure one commit, then repeat it with its superblock write torn. */
    memcpy(saved,persist,sizeof(saved));
    tear_edit(file,created);
    operation=0;
    assert(!efs_commit(&f,0,0));
    const unsigned ops=operation;
    assert(ops>=2);
    memcpy(persist,saved,sizeof(persist));
    restart();
    tear_edit(file,created);
    operation=0; fail_at=ops-1; style=1; /* superblock write precedes the last flush */
    assert(efs_commit(&f,0,0)==EFS_IO);
    restart();
    return ops;
}
static unsigned tear_next_superblock(void) { return tear_superblock("/keep/file","/keep/new"); }
static void expect_survivor(uint64_t gen) {
    efs_info info;
    size_t n;
    assert(efs_generation(&f)==gen);
    assert(!efs_read(&f,0,"/keep/file",0,scratch,8,&n) && n==8 && !memcmp(scratch,"survives",8));
    assert(efs_stat(&f,0,0,"/keep/new",&info)==EFS_MISSING);
}
static void namespace_accept_surviving(const char *quarantined_image) {
    efs_oid id, now;
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/keep",EFS_DIR) && !efs_create(&f,"/keep/file",EFS_FILE) &&
           !efs_write(&f,"/keep/file",0,"survives",8) && !efs_commit(&f,0,0));
    restart();
    assert(!efs_namespace_quarantined(&f) && !efs_identity(&f,0,0,"/keep/file",&id));
    assert(efs_namespace_accept_surviving(&f,0,0)==EFS_STATE); /* nothing to accept */
    const uint64_t kept=efs_generation(&f);
    tear_next_superblock();

    /* Quarantined: the survivor is readable and writes are refused. */
    assert(efs_namespace_quarantined(&f));
    expect_survivor(kept);
    if(quarantined_image) { /* durable bytes, for the efs-recover check */
        FILE *out=fopen(quarantined_image,"wb");
        assert(out && fwrite(persist,1,sizeof(persist),out)==sizeof(persist) && !fclose(out));
    }
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep/other",EFS_FILE) &&
           efs_commit(&f,0,0)==EFS_STATE);
    efs_discard(&f);
    assert(!efs_begin(&f,"/") && efs_namespace_accept_surviving(&f,0,0)==EFS_STATE);
    efs_discard(&f);

    /* Stopping before publication leaves the quarantine in place. */
    assert(efs_namespace_accept_surviving(&f,stop_accept,0)==EFS_STOP);
    restart();
    assert(efs_namespace_quarantined(&f));
    expect_survivor(kept);

    /* Accepting publishes the survivor as the next generation, with the
       internal locator watermark raised past the readable lost root. */
    const uint8_t *lost=persist[root_block(1-f.active)];
    uint64_t lost_mark=get64(lost+R_NEXT);
    assert(lost_mark>f.cur.next_object);
    assert(!efs_namespace_accept_surviving(&f,0,0) && !efs_namespace_quarantined(&f));
    assert(f.cur.next_object==lost_mark);
    expect_survivor(kept+1);
    assert(!efs_identity(&f,0,0,"/keep/file",&now) && oid_eq(now,id));
    restart();
    assert(!efs_namespace_quarantined(&f));
    expect_survivor(kept+1);
    assert(!efs_identity(&f,0,0,"/keep/file",&now) && oid_eq(now,id));
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep/after",EFS_FILE) &&
           !efs_write(&f,"/keep/after",0,"ok",2) && !efs_commit(&f,0,0));
    restart();
    assert(!efs_namespace_quarantined(&f) && efs_generation(&f)==kept+2);
    assert(!efs_identity(&f,0,0,"/keep/file",&now) && oid_eq(now,id));

    /* A damaged root bank behind a valid newer superblock: that generation
       was published, and accepting the survivor discards it. */
    const uint64_t before=efs_generation(&f);
    size_t n;
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/keep/after",0,"no",2) && !efs_commit(&f,0,0));
    persist[root_block(f.active)][200]^=1;
    restart();
    assert(efs_namespace_quarantined(&f) && efs_generation(&f)==before);
    assert(!efs_read(&f,0,"/keep/after",0,scratch,2,&n) && n==2 && !memcmp(scratch,"ok",2));
    assert(!efs_namespace_accept_surviving(&f,0,0));
    restart();
    assert(!efs_namespace_quarantined(&f) && efs_generation(&f)==before+1);
    assert(!efs_read(&f,0,"/keep/after",0,scratch,2,&n) && n==2 && !memcmp(scratch,"ok",2));
    assert(!efs_identity(&f,0,0,"/keep/file",&now) && oid_eq(now,id));

    /* A volume without the namespace feature never needs this. */
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep",EFS_DIR) &&
           !efs_create(&f,"/keep/file",EFS_FILE) && !efs_write(&f,"/keep/file",0,"survives",8) &&
           !efs_commit(&f,0,0));
    restart();
    tear_next_superblock();
    assert(!efs_namespace_quarantined(&f));
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep/other",EFS_FILE) && !efs_commit(&f,0,0));
    puts("EFS namespace recovery acceptance: torn superblock and damaged bank quarantined, interrupted acceptance kept, survivor republished writable with identities PASS");
}
/* A torn activation commit leaves a legacy survivor in quarantine, because
   the damaged side's bank holds a namespace root. Accepting keeps the
   volume legacy and writable, and a later activation still works. */
static void legacy_tear_edit(void) {
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) && !efs_create(&f,"/created",EFS_FILE));
}
static void namespace_accept_legacy_survivor(void) {
    efs_oid id;
    efs_info info;
    size_t n;
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/data",EFS_FILE) &&
           !efs_write(&f,"/data",0,"legacy",6) && !efs_commit(&f,0,0));
    restart();
    const uint64_t kept=efs_generation(&f);
    memcpy(saved,persist,sizeof(saved));
    legacy_tear_edit();
    operation=0;
    assert(!efs_commit(&f,0,0));
    const unsigned ops=operation;
    memcpy(persist,saved,sizeof(persist));
    restart();
    legacy_tear_edit();
    operation=0; fail_at=ops-1; style=1;
    assert(efs_commit(&f,0,0)==EFS_IO);
    restart();
    assert(efs_namespace_quarantined(&f) && !f.cur.namespace_mode);
    assert(!efs_namespace_accept_surviving(&f,0,0));
    restart();
    assert(!efs_namespace_quarantined(&f) && f.dev.write && efs_generation(&f)==kept+1);
    assert(!f.cur.namespace_mode && efs_stat(&f,0,0,"/created",&info)==EFS_MISSING);
    assert(!efs_read(&f,0,"/data",0,scratch,6,&n) && n==6 && !memcmp(scratch,"legacy",6));
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) && !efs_commit(&f,0,0));
    restart();
    assert(f.cur.namespace_mode==EFS_NS_RANDOM128 && !efs_identity(&f,0,0,"/data",&id));
    puts("EFS namespace recovery acceptance: torn activation keeps a legacy survivor, which accepts and reactivates PASS");
}
/* Sequential IDs may have left the volume, so their quarantine stays. */
static void namespace_accept_refuses_sequential(void) {
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/data",EFS_FILE) && !efs_write(&f,"/data",0,"legacy",6) &&
           !efs_commit(&f,0,0));
    assert(f.active==1);
    strip_ids(persist,1);
    restart();
    tear_superblock("/data","/created");
    assert(efs_namespace_quarantined(&f));
    assert(efs_namespace_accept_surviving(&f,0,0)==EFS_UNSUPPORTED && efs_namespace_quarantined(&f));
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/other",EFS_FILE) && efs_commit(&f,0,0)==EFS_STATE);
    efs_discard(&f);

    /* Pin damage is a separate problem; acceptance must not lift it. */
    efs_pin pin;
    format();
    put(persist[0]+56,8,EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE); seal(persist[0]);
    restart();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) && !efs_create(&f,"/data",EFS_FILE) &&
           !efs_write(&f,"/data",0,"pinned",6) && !efs_commit(&f,0,0));
    restart();
    assert(!efs_pin_current(&f,&pin,0,0) && efs_has_pin(&f,pin.gen));
    const uint64_t pinned_tree=f.data_end+2; /* pin slot 0's archived root */
    tear_superblock("/data","/created");
    assert(efs_namespace_quarantined(&f));
    persist[pinned_tree][200]^=1;
    restart();
    assert(f.pin_damaged && !f.dev.write && !efs_namespace_quarantined(&f));
    assert(efs_namespace_accept_surviving(&f,0,0)==EFS_STATE && !f.dev.write);
    puts("EFS namespace recovery acceptance: sequential-ID and pin-damaged quarantines refused and kept PASS");
}
/* Renaming a directory rewrites every descendant's cached path. If any
   projected path would exceed the bound, nothing may change. */
static void namespace_rename_bounds(void) {
    char longest[EFS_PATH];
    efs_oid dir, deep, sibling, now;
    efs_info info;
    size_t n;
    memcpy(longest,"/a/",3);
    memset(longest+3,'x',EFS_PATH-4);
    longest[EFS_PATH-1]=0;
    assert(strlen(longest)==EFS_PATH-1);
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/a",EFS_DIR) && !efs_create(&f,"/a/short",EFS_FILE) &&
           !efs_create(&f,longest,EFS_FILE) && !efs_write(&f,longest,0,"deep",4) &&
           !efs_identity(&f,1,0,"/a",&dir) && !efs_identity(&f,1,0,longest,&deep) &&
           !efs_identity(&f,1,0,"/a/short",&sibling));
    /* One byte longer pushes only the deepest descendant past the bound. */
    assert(efs_rename(&f,"/a","/ab")==EFS_PATH_ERROR);
    assert(!efs_identity(&f,1,0,"/a",&now) && oid_eq(now,dir));
    assert(!efs_identity(&f,1,0,longest,&now) && oid_eq(now,deep));
    assert(!efs_identity(&f,1,0,"/a/short",&now) && oid_eq(now,sibling));
    assert(efs_stat(&f,1,0,"/ab",&info)==EFS_MISSING &&
           efs_stat(&f,1,0,"/ab/short",&info)==EFS_MISSING);
    /* The same length still fits, so the bound is not over-strict. */
    char moved[EFS_PATH];
    memcpy(moved,longest,EFS_PATH);
    moved[1]='b';
    assert(!efs_rename(&f,"/a","/b"));
    assert(!efs_identity(&f,1,0,"/b",&now) && oid_eq(now,dir));
    assert(!efs_identity(&f,1,0,moved,&now) && oid_eq(now,deep));
    assert(!efs_commit(&f,0,0));
    restart();
    assert(!efs_identity(&f,0,0,moved,&now) && oid_eq(now,deep));
    assert(!efs_identity(&f,0,0,"/b/short",&now) && oid_eq(now,sibling));
    assert(!efs_read(&f,0,moved,0,scratch,4,&n) && n==4 && !memcmp(scratch,"deep",4));
    assert(efs_stat(&f,0,0,longest,&info)==EFS_MISSING);
    puts("EFS namespace rename bounds: over-long descendant refused atomically, same length moves PASS");
}
typedef struct { efs_oid id; unsigned calls, fail_after; } entropy_script;
static int scripted_entropy(void *ctx,uint8_t id[16]) {
    entropy_script *script=ctx;
    if(++script->calls>script->fail_after) return 0;
    memcpy(id,script->id.bytes,16);
    return 1;
}
static void namespace_random_ids(void) {
    efs_oid root, original, abandoned, fresh, check;
    efs_info info;
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep",EFS_DIR));
    efs_set_entropy(&f,0,0);
    assert(efs_namespace_enable(&f)==EFS_UNSUPPORTED);
    entropy_script script={.id={{0x11}},.fail_after=1};
    efs_set_entropy(&f,scripted_entropy,&script);
    assert(efs_namespace_enable(&f)==EFS_IO && script.calls==2);
    assert(efs_identity(&f,1,0,"/keep",&original)==EFS_UNSUPPORTED &&
           !efs_stat(&f,1,0,"/keep",&info) && info.kind==EFS_DIR && !operation);
    efs_set_entropy(&f,host_entropy,0);
    assert(!efs_namespace_enable(&f) && !efs_identity(&f,1,0,"/",&root) &&
           !efs_identity(&f,1,0,"/keep",&original) && !oid_eq(root,original));
    assert(!efs_commit(&f,0,0));
    memcpy(golden,persist,sizeof(golden));
    restart();

    assert(!efs_begin(&f,"/") && !efs_create(&f,"/keep/object",EFS_FILE));
    const uint64_t locator=f.overlay.next_object-1;
    assert(!efs_identity(&f,1,0,"/keep/object",&abandoned) && !efs_commit(&f,0,0));
    /* Restore both banks and all data, not merely fall back within one mount. */
    memcpy(persist,golden,sizeof(persist));
    restart();
    assert(efs_generation(&f)==2 && !efs_begin(&f,"/"));
    assert(!efs_identity(&f,1,0,"/",&check) && oid_eq(check,root));
    assert(!efs_identity(&f,1,0,"/keep",&check) && oid_eq(check,original));
    assert(efs_stat(&f,1,0,"/keep/object",&info)==EFS_MISSING);
    assert(f.overlay.next_object==locator);

    efs_set_entropy(&f,0,0);
    assert(efs_create(&f,"/keep/object",EFS_FILE)==EFS_UNSUPPORTED);
    script=(entropy_script){.id=root,.fail_after=100};
    efs_set_entropy(&f,scripted_entropy,&script);
    assert(efs_create(&f,"/keep/object",EFS_FILE)==EFS_IO && script.calls==8);
    script=(entropy_script){.fail_after=100};
    assert(efs_create(&f,"/keep/object",EFS_FILE)==EFS_IO && script.calls==8);
    assert(f.overlay.next_object==locator && !operation && !f.touched &&
           efs_stat(&f,1,0,"/keep/object",&info)==EFS_MISSING);
    efs_set_entropy(&f,host_entropy,0);
    assert(!efs_create(&f,"/keep/object",EFS_FILE) && f.overlay.next_object==locator+1 &&
           !efs_identity(&f,1,0,"/keep/object",&fresh) && !oid_eq(fresh,abandoned) &&
           !efs_commit(&f,0,0));
    restart();
    assert(!efs_identity(&f,0,0,"/keep/object",&check) && oid_eq(check,fresh));
    assert(!efs_identity(&f,0,0,"/",&check) && oid_eq(check,root));

    /* The alternate bank still holds fresh even after deletion in the draft. */
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/keep/object"));
    script=(entropy_script){.id=fresh,.fail_after=100};
    efs_set_entropy(&f,scripted_entropy,&script);
    assert(efs_create(&f,"/replacement",EFS_FILE)==EFS_IO && script.calls==8);
    efs_discard(&f);

    /* CRC-valid corruption: a canonical row may neither share an ID with
       another object nor introduce zero. The older bank stays readable. */
    const unsigned slot=f.active;
    const uint64_t leaf=leaf_block(slot,1,0);
    uint8_t *rows=volatile_disk[leaf]+32;
    assert(get32(volatile_disk[leaf]+16)>=2);
    memcpy(rows+OBJECT_RECORD+8,rows+8,16);
    reseal_leaf(volatile_disk,slot,1,0);
    assert(!efs_mount(&f,dev) && efs_generation(&f)==2 && !f.dev.write);
    restart();
    memset(rows+OBJECT_RECORD+8,0,16);
    reseal_leaf(volatile_disk,slot,1,0);
    assert(!efs_mount(&f,dev) && efs_generation(&f)==2 && !f.dev.write);
    puts("EFS random IDs: snapshot restore, atomic entropy refusal, retained collision and corrupt ID rejection PASS");
}

static void namespace_object_target(void) {
    efs_target target, invalid;
    efs_info info;
    size_t got;
    char out[8];
    format();
    assert(efs_target_file(&f,"/",&target)==EFS_UNSUPPORTED);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/alpha",EFS_FILE) && !efs_create(&f,"/scoped",EFS_DIR) &&
           !efs_replace(&f,"/alpha","abcdef",6) &&
           !efs_commit(&f,0,0));
    assert(efs_target_file(&f,"/",&target)==EFS_KIND);
    assert(!efs_target_file(&f,"/alpha",&target));
    efs_target dir;
    assert(efs_target_directory(&f,"/alpha",&dir)==EFS_KIND);
    assert(!efs_target_directory(&f,"/scoped",&dir));
    assert(!efs_directory_current(&f,"/scoped",&dir));
    invalid=dir; invalid.lineage[0]^=1;
    assert(efs_directory_current(&f,"/scoped",&invalid)==EFS_STALE);
    assert(efs_single_file(&f,0,"/scoped")==EFS_KIND);
    assert(!efs_single_file(&f,0,"/alpha"));
    assert(!efs_target_stat(&f,&target,&info) && info.size==6 && info.kind==EFS_FILE);
    assert(!efs_begin(&f,"/scoped") && efs_target_write(&f,&target,0,"wrong",5)==EFS_DENIED);
    efs_discard(&f);
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/alpha","/beta") &&
           !efs_link(&f,"/beta","/alias") && !efs_create(&f,"/alpha",EFS_FILE) &&
           !efs_replace(&f,"/alpha","other",5) && !efs_target_replace(&f,&target,"draft!",6));
    assert(efs_single_file(&f,1,"/beta")==EFS_DENIED);
    assert(efs_single_file(&f,1,"/alias")==EFS_DENIED);
    assert(efs_single_file(&f,1,"/absent")==EFS_MISSING);
    assert(!efs_target_read(&f,&target,1,out,4,&got) && got==4 && !memcmp(out,"bcde",4));
    assert(!efs_commit(&f,0,0));
    restart();
    assert(!efs_target_read(&f,&target,1,out,4,&got) && got==4 && !memcmp(out,"raft",4));
    assert(!efs_target_read(&f,&target,6,out,sizeof(out),&got) && !got);
    assert(!efs_begin(&f,"/") && !efs_target_write(&f,&target,1,"JET",3) && !efs_commit(&f,0,0));
    assert(!efs_read(&f,0,"/alias",0,out,sizeof(out),&got) && got==6 && !memcmp(out,"dJETt!",6));
    assert(!efs_read(&f,0,"/alpha",0,out,sizeof(out),&got) && got==5 && !memcmp(out,"other",5));
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/beta") && !efs_commit(&f,0,0));
    assert(!efs_target_stat(&f,&target,&info) && info.size==6);
    invalid=target; invalid.volume[0]^=1;
    assert(efs_target_stat(&f,&invalid,&info)==EFS_STALE && !info.size);
    assert(!efs_begin(&f,"/") && efs_target_replace(&f,&invalid,"wrong",5)==EFS_STALE);
    assert(efs_target_stream_begin(&f,&invalid,6)==EFS_STALE);
    assert(!efs_target_stream_begin(&f,&target,6));
    assert(!efs_stream_push(&f,"new",3) && !efs_stream_push(&f,"est",3));
    assert(!efs_stream_finish(&f));
    efs_discard(&f);
    assert(!efs_target_read(&f,&target,0,out,sizeof(out),&got) && got==6 && !memcmp(out,"dJETt!",6));
    assert(!efs_begin(&f,"/") && !efs_target_stream_begin(&f,&target,6));
    assert(!efs_stream_push(&f,"newest",6) && !efs_stream_finish(&f) && !efs_commit(&f,0,0));
    assert(!efs_target_read(&f,&target,0,out,sizeof(out),&got) && got==6 && !memcmp(out,"newest",6));
    invalid=target; invalid.root.bytes[0]^=1;
    assert(efs_target_stat(&f,&invalid,&info)==EFS_STALE);
    invalid=target; invalid.minimum_generation=efs_generation(&f)+1;
    assert(efs_target_read(&f,&invalid,0,out,sizeof(out),&got)==EFS_STALE && !got);
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/alias") && !efs_commit(&f,0,0));
    assert(efs_target_read(&f,&target,0,out,sizeof(out),&got)==EFS_STALE && !got);
    assert(!efs_begin(&f,"/") && efs_target_write(&f,&target,0,"wrong",5)==EFS_STALE);
    efs_discard(&f);
    assert(!efs_directory_current(&f,"/scoped",&dir));
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/scoped","/moved-dir") &&
           !efs_create(&f,"/scoped",EFS_DIR) && !efs_commit(&f,0,0));
    assert(efs_directory_current(&f,"/scoped",&dir)==EFS_STALE);
    /* The resident must always check at the stored grant binding. */
    assert(!efs_directory_current(&f,"/moved-dir",&dir));
    puts("EFS target: path-free reads and writes survive rename, alias and remount; stale after final unlink PASS");
}

static void namespace_random_read_lease(void) {
    efs_oid root, object, fresh;
    efs_info info;
    uint64_t lease;
    size_t got;
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/old",EFS_FILE) && !efs_write(&f,"/old",0,"old",3) &&
           !efs_commit(&f,0,0));
    assert(!efs_identity(&f,0,0,"/",&root) &&
           !efs_identity(&f,0,0,"/old",&object) &&
           !efs_lease_open(&f,"/old",&lease,&info));
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/old") &&
           !efs_commit(&f,0,0) && !efs_checkpoint(&f));
    const efs_file_lease *held=&f.files_held[0];
    assert(held->gen==2 && held->namespace_mode==EFS_NS_RANDOM128 &&
           oid_eq(held->root_oid,root) && oid_eq(held->object.oid,object));
    assert(!efs_lease_read(&f,lease,0,scratch,3,&got) && got==3 && !memcmp(scratch,"old",3));
    entropy_script collision={.id=object,.fail_after=8};
    efs_set_entropy(&f,scripted_entropy,&collision);
    assert(!efs_begin(&f,"/") && efs_create(&f,"/new",EFS_FILE)==EFS_IO);
    efs_set_entropy(&f,host_entropy,0);
    assert(!efs_create(&f,"/new",EFS_FILE) &&
           !efs_identity(&f,1,0,"/new",&fresh) && !oid_eq(fresh,object) &&
           !efs_commit(&f,0,0) && !efs_lease_close(&f,lease));
    puts("EFS random ID lease: retains mode, IDs and old bytes across root rotation PASS");
}

static void retained_file_leases(void) {
    uint64_t old[EFS_FILE_LEASES], fresh, snapshot;
    efs_info info;
    size_t got;
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/shared",EFS_FILE) && !efs_write(&f,"/shared",0,"old",3) &&
           !efs_commit(&f,0,0));
    for(unsigned i=0;i<EFS_FILE_LEASES;i++) {
        assert(!efs_lease_open(&f,"/shared",&old[i],&info) && info.size==3);
        if(i) assert(old[i]>old[i-1]);
    }
    assert(efs_lease_open(&f,"/shared",&fresh,&info)==EFS_LIMIT);
    assert(!efs_snapshot_open(&f,"/",&snapshot) && snapshot>old[EFS_FILE_LEASES-1]);
    assert(!efs_lease_retain(&f,old[0]));
    assert(!efs_lease_close(&f,old[0]));
    assert(!efs_lease_close(&f,old[1]));
    assert(efs_lease_retain(&f,old[1])==EFS_STALE);
    assert(!efs_begin(&f,"/") && !efs_unlink(&f,"/shared") &&
           !efs_create(&f,"/shared",EFS_FILE) && !efs_write(&f,"/shared",0,"new",3) &&
           !efs_commit(&f,0,0) && !efs_checkpoint(&f));
    assert(!efs_lease_open(&f,"/shared",&fresh,&info) && fresh>snapshot);
    assert(!efs_lease_read(&f,fresh,0,scratch,3,&got) && got==3 && !memcmp(scratch,"new",3));
    for(unsigned i=0;i<24;i++) {
        assert(!efs_begin(&f,"/") && !efs_write(&f,"/shared",0,"now",3) && !efs_commit(&f,0,0));
        assert(!efs_lease_read(&f,old[0],0,scratch,3,&got) && got==3 && !memcmp(scratch,"old",3));
        assert(!efs_snapshot_read(&f,snapshot,"/shared",0,scratch,3,&got) &&
               got==3 && !memcmp(scratch,"old",3));
        assert(!efs_lease_read(&f,fresh,0,scratch,3,&got) && got==3 && !memcmp(scratch,"new",3));
    }
    assert(!efs_lease_close(&f,old[0]));
    assert(efs_lease_read(&f,old[0],0,scratch,3,&got)==EFS_STALE && got==0);
    for(unsigned i=2;i<EFS_FILE_LEASES;i++) assert(!efs_lease_close(&f,old[i]));
    assert(!efs_snapshot_read(&f,snapshot,"/shared",0,scratch,3,&got) &&
           got==3 && !memcmp(scratch,"old",3));
    assert(!efs_lease_close(&f,snapshot));
    assert(!efs_lease_read(&f,fresh,0,scratch,3,&got) && got==3 && !memcmp(scratch,"new",3));
    restart();
    assert(efs_lease_read(&f,fresh,0,scratch,3,&got)==EFS_STALE && got==0);
    assert(!efs_snapshot_open(&f,"/",&snapshot) && snapshot>fresh);
    assert(efs_lease_retain(&f,snapshot)==EFS_STALE);
    assert(!efs_lease_open(&f,"/shared",&fresh,&info) && fresh>snapshot);
    assert(!efs_lease_close(&f,snapshot));
    assert(!efs_lease_close(&f,fresh) && f.nlease_runs==0);
    puts("EFS file leases: independent file and working copy views, bounded slots, shared reference and remount revocation PASS");
}

static void file_lease_extent_pressure(void) {
    /* Enough runs per file that fewer than the lease slots fill the table. */
    enum { RUNS=EFS_LEASE_EXTENTS/48+1, FULL=EFS_LEASE_EXTENTS/RUNS };
    uint64_t tokens[FULL], refused=0, empty, new;
    efs_info info;
    size_t got;
    format();
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/sparse",EFS_FILE) &&
           !efs_create(&f,"/empty",EFS_FILE));
    for(unsigned i=0;i<RUNS-1;i++) {
        if(i && !(i%EFS_RAM_PAGES)) assert(!efs_commit(&f,0,0) && !efs_begin(&f,"/"));
        assert(!efs_write(&f,"/sparse",2*EFS_BLOCK*i,"A",1));
    }
    assert(!efs_commit(&f,0,0) && !efs_begin(&f,"/") &&
           !efs_write(&f,"/sparse",2*EFS_BLOCK*(RUNS-1),"Z",1) && !efs_commit(&f,0,0));
    for(unsigned i=0;i<FULL;i++) assert(!efs_lease_open(&f,"/sparse",&tokens[i],&info));
    assert(f.nlease_runs==FULL*RUNS && FULL<(unsigned)EFS_FILE_LEASES);
    assert(efs_lease_open(&f,"/sparse",&refused,&info)==EFS_LIMIT && !refused);
    assert(!efs_lease_open(&f,"/empty",&empty,&info) && !info.size);
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/sparse",2*EFS_BLOCK*(RUNS-1),"N",1) &&
           !efs_commit(&f,0,0) && !efs_checkpoint(&f));
    assert(!efs_lease_close(&f,tokens[FULL/2]));
    assert(!efs_lease_open(&f,"/sparse",&new,&info));
    assert(!efs_lease_read(&f,tokens[FULL-1],2*EFS_BLOCK*(RUNS-1)-1,scratch,2,&got) &&
           got==2 && !scratch[0] && scratch[1]=='Z');
    assert(!efs_lease_read(&f,new,2*EFS_BLOCK*(RUNS-1),scratch,1,&got) && got==1 && scratch[0]=='N');
    assert(!efs_lease_read(&f,empty,0,scratch,1,&got) && !got);
    for(unsigned i=FULL;i--;) if(i!=FULL/2) assert(!efs_lease_close(&f,tokens[i]));
    assert(!efs_lease_close(&f,new) && !efs_lease_close(&f,empty) && !f.nlease_runs);
    puts("EFS lease extent pressure: bounded refusal, empty files, compacted middle slot and reclaim PASS");
}

static void namespace_sequential_upgrade(void) {
    efs_oid old, file, check;
    efs_info info;
    format();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/data",EFS_FILE) && !efs_write(&f,"/data",0,"legacy",6) &&
           !efs_link(&f,"/data","/same") && !efs_commit(&f,0,0));
    /* Materialize the precise former wire mode, including its alias row. */
    assert(f.active==1);
    strip_ids(persist,1);
    restart();
    assert(efs_generation(&f)==2 && efs_identity(&f,0,0,"/data",&old)==EFS_UNSUPPORTED &&
           !efs_stat(&f,0,0,"/same",&info) && info.size==6);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_identity(&f,1,0,"/data",&file) && !efs_identity(&f,1,0,"/same",&check) &&
           oid_eq(file,check) && !efs_commit(&f,0,0));
    restart();
    size_t n;
    assert(efs_generation(&f)==3 && efs_identity(&f,0,2,"/same",&old)==EFS_UNSUPPORTED &&
           !efs_identity(&f,0,0,"/same",&check) && oid_eq(check,file) &&
           !efs_read_version(&f,2,"/same",0,scratch,6,&n) && n==6 && !memcmp(scratch,"legacy",6));
    puts("EFS random IDs: former sequential namespace upgrades explicitly, retaining old aliases and bytes PASS");
}

typedef struct { uint64_t now; unsigned calls; } test_clock;
static uint64_t scripted_clock(void *ctx) {
    test_clock *c=ctx;
    ++c->calls;
    return c->now;
}
static efs_info stat_of(const char *path) {
    efs_info info;
    assert(!efs_stat(&f,0,0,path,&info));
    return info;
}
/* Slot holding a generation: gen 1 is in bank 0 after format, then alternate. */
static unsigned bank_of(uint64_t gen) { return (unsigned)((gen+1)%2); }
static void timestamps(void) {
    test_clock c={0,0};
    uint64_t t=0;
    seeded(); restart();
    assert(efs_generation(&f)==2 && efs_published(&f,0,&t)==EFS_UNSUPPORTED);
    efs_info info=stat_of("/work/model");
    assert(!info.timed && !info.created && !info.modified);
    /* Enabling needs a root draft and a clock that reports a time. */
    assert(efs_times_enable(&f)==EFS_STATE);
    assert(!efs_begin(&f,"/work") && efs_times_enable(&f)==EFS_DENIED);
    efs_discard(&f);
    assert(!efs_begin(&f,"/") && efs_times_enable(&f)==EFS_UNSUPPORTED);
    efs_set_clock(&f,scripted_clock,&c);
    assert(efs_times_enable(&f)==EFS_UNSUPPORTED);
    c.now=1000;
    assert(!efs_times_enable(&f) && !efs_times_enable(&f));
    assert(!efs_create(&f,"/work/new",EFS_FILE));
    c.calls=0;
    assert(!efs_commit(&f,0,0) && c.calls==1 && efs_generation(&f)==3);
    assert(get64(persist[bank_of(3)?N-1:0]+56)&EFS_FEATURE_TIMES);
    assert(!efs_published(&f,0,&t) && t==1000);
    assert(efs_published(&f,2,&t)==EFS_UNSUPPORTED);
    info=stat_of("/work/model");
    assert(info.timed && !info.created && !info.modified); /* existing: unknown */
    info=stat_of("/work/new");
    assert(info.timed && info.created==1000 && info.modified==1000);
    info=stat_of("/");
    assert(info.timed && !info.created);

    /* A content change moves only that object's modification time. Mount
       clears the clock, like the entropy source. */
    restart();
    assert(!efs_begin(&f,"/work") && !efs_write(&f,"/work/model",1,"x",1));
    c.now=2000;
    assert(!efs_commit(&f,0,0) && !efs_published(&f,0,&t) && t==0); /* no clock bound */
    info=stat_of("/work/model");
    assert(!info.created && !info.modified);
    efs_set_clock(&f,scripted_clock,&c);
    assert(!efs_begin(&f,"/work") && !efs_write(&f,"/work/new",0,"hello",5));
    assert(!efs_commit(&f,0,0) && efs_generation(&f)==5);
    info=stat_of("/work/new");
    assert(info.created==1000 && info.modified==2000);
    c.now=3000;  /* truncation is a content change */
    assert(!efs_begin(&f,"/work") && !efs_resize(&f,"/work/new",2) && !efs_commit(&f,0,0));
    assert(stat_of("/work/new").modified==3000);
    c.now=3500;  /* replace, even with the same bytes, is a write */
    assert(!efs_begin(&f,"/work") && !efs_replace(&f,"/work/new","he",2) && !efs_commit(&f,0,0));
    assert(stat_of("/work/new").modified==3500);
    /* An empty file replaced by empty content is still a replacement,
       through the path and the file-ID APIs alike. */
    c.now=3600;
    assert(!efs_begin(&f,"/work") && !efs_create(&f,"/work/empty",EFS_FILE) && !efs_commit(&f,0,0));
    assert(stat_of("/work/empty").modified==3600 && !stat_of("/work/empty").size);
    c.now=3700;
    assert(!efs_begin(&f,"/work") && !efs_replace(&f,"/work/empty","",0) && !efs_commit(&f,0,0));
    assert(stat_of("/work/empty").modified==3700 && stat_of("/work/empty").created==3600);
    /* The replacement record survives a draft that first replaced and
       deleted more temporary files than a tree can hold. */
    c.now=3750;
    assert(!efs_begin(&f,"/work"));
    for(unsigned i=0;i<EFS_ENTRIES;i++) {
        char path[32];
        snprintf(path,sizeof(path),"/work/t%u",i);
        assert(!efs_create(&f,path,EFS_FILE) && !efs_replace(&f,path,"",0) && !efs_unlink(&f,path));
    }
    assert(!efs_replace(&f,"/work/empty","",0) && !efs_commit(&f,0,0));
    assert(stat_of("/work/empty").modified==3750);
    /* A draft that does not replace it leaves its time alone. */
    c.now=3900;
    assert(!efs_begin(&f,"/work") && !efs_write(&f,"/work/new",0,"he",2) && !efs_commit(&f,0,0));
    assert(stat_of("/work/empty").modified==3750);
    assert(!efs_begin(&f,"/work") && !efs_unlink(&f,"/work/empty") && !efs_commit(&f,0,0));
    c.now=3500;
    assert(!efs_begin(&f,"/work") && !efs_replace(&f,"/work/new","he",2) && !efs_commit(&f,0,0));
    c.now=4000;  /* a checkpoint publishes without touching objects */
    assert(!efs_checkpoint(&f) && !efs_published(&f,0,&t) && t==4000);
    assert(stat_of("/work/new").modified==3500 && stat_of("/work/new").created==1000);
    const uint64_t gen=efs_generation(&f);
    assert(!efs_published(&f,gen-1,&t) && t==3500);
    /* Times survive remount and are read back from disk. */
    restart();
    assert(efs_generation(&f)==gen && !efs_published(&f,0,&t) && t==4000);
    info=stat_of("/work/new");
    assert(info.created==1000 && info.modified==3500 && info.size==2);

    /* A superblock that disagrees with its root's timestamp flag is
       invalid; mount falls back to the other bank. */
    uint8_t *super=persist[bank_of(gen)?N-1:0];
    put(super+56,8,get64(super+56)&~(uint64_t)EFS_FEATURE_TIMES); seal(super);
    restart();
    assert(efs_generation(&f)==gen-1);
    /* So is a timestamp flag set without the feature. */
    memcpy(persist,golden,sizeof(golden));
    uint8_t *root=persist[root_block(1)];
    put(root+28,4,get64(root+28)|0x100); seal(root);
    restart();
    assert(efs_generation(&f)==1);
    puts("EFS timestamps: enable needs a clock, created/modified/published per commit, unknown without a clock, feature checked against roots PASS");
}
static void timestamps_namespace(const char *witness) {
    test_clock c={10,0};
    format();
    efs_set_clock(&f,scripted_clock,&c);
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) && !efs_times_enable(&f) &&
           !efs_create(&f,"/d",EFS_DIR) && !efs_create(&f,"/d/x",EFS_FILE) &&
           !efs_write(&f,"/d/x",0,"data",4) && !efs_commit(&f,0,0));
    c.now=20;  /* rename changes no object time */
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/d/x","/d/y") && !efs_commit(&f,0,0));
    efs_info info=stat_of("/d/y");
    assert(info.created==10 && info.modified==10);
    c.now=30;  /* nor does a link; the alias shares the object's times */
    assert(!efs_begin(&f,"/") && !efs_link(&f,"/d/y","/d/z") && !efs_commit(&f,0,0));
    info=stat_of("/d/z");
    assert(info.created==10 && info.modified==10);
    uint64_t t;
    assert(!efs_published(&f,0,&t) && t==30);
    restart();
    const uint64_t gen=efs_generation(&f);
    assert(gen==4 && stat_of("/d/z").modified==10 && stat_of("/d/y").created==10);
    if(witness) {
        FILE *out=fopen(witness,"wb");
        assert(out && fwrite(persist,EFS_BLOCK,N,out)==N && !fclose(out));
    }
    /* A newer bank that consistently drops timestamps while the older one
       has them is a downgrade: the volume refuses to mount. */
    memcpy(golden,persist,sizeof(golden));
    assert(bank_of(gen)==1 && f.active==1);
    uint8_t *super=persist[N-1], *index=persist[root_block(1)];
    put(super+56,8,get64(super+56)&~(uint64_t)EFS_FEATURE_TIMES);
    put(index+28,4,get64(index+28)&0xff); memset(index+R_PUBLISHED,0,8);
    for(unsigned i=0;i<root_in(1)->layout.nleaf[1];i++) {
        uint8_t *rows=private_leaf(persist,1,1,i);
        for(unsigned k=0;k<get32(rows+16);k++) memset(rows+32+OBJECT_RECORD*k+40,0,16);
        reseal_leaf(persist,1,1,i);
    }
    seal(super); seal(index);
    memcpy(volatile_disk,persist,sizeof(persist));
    assert(efs_mount(&f,dev)==EFS_FORMAT);
    memcpy(persist,golden,sizeof(golden)); restart();
    /* An object record's reserved tail must stay zero. */
    uint8_t *leaf=private_leaf(persist,1,1,0);
    leaf[32+OBJECT_RECORD-1]=1; reseal_leaf(persist,1,1,0);
    restart();
    assert(efs_generation(&f)==gen-1);
    memcpy(persist,golden,sizeof(golden)); restart();
    efs_set_clock(&f,scripted_clock,&c);
    /* Object-bound writes (file capabilities) are stamped like path writes. */
    efs_target target;
    assert(!efs_target_file(&f,"/d/y",&target));
    c.now=40;
    assert(!efs_begin(&f,"/") && !efs_target_write(&f,&target,4,"!",1) && !efs_commit(&f,0,0));
    assert(!efs_target_stat(&f,&target,&info) && info.timed && info.created==10 && info.modified==40);
    assert(stat_of("/d/z").modified==40);
    restart();
    assert(efs_generation(&f)==5 && stat_of("/d/y").modified==40 && stat_of("/d/y").created==10);
    /* Empty replaced by empty through the file-ID API is a write too. */
    efs_set_clock(&f,scripted_clock,&c);
    efs_target empty_target;
    c.now=50;
    assert(!efs_begin(&f,"/") && !efs_create(&f,"/d/e",EFS_FILE) && !efs_commit(&f,0,0));
    assert(!efs_target_file(&f,"/d/e",&empty_target));
    c.now=60;
    assert(!efs_begin(&f,"/") && !efs_target_replace(&f,&empty_target,"",0) && !efs_commit(&f,0,0));
    assert(stat_of("/d/e").created==50 && stat_of("/d/e").modified==60 && !stat_of("/d/e").size);
    puts("EFS timestamps: renames and links keep object times; object-bound writes stamp; alias rows carry none; no downgrade PASS");
}
static int zero_entropy(void *ctx,uint8_t out[16]) {
    (void)ctx;
    memset(out,0,16);
    return 1;
}
static void lineage_recovery(void) {
    uint8_t legacy[16]={0}, a[16], b[16], c[16], out[16];
    uint64_t since=9;
    efs_pin pin;
    efs_target target;
    efs_info info;
    format();
    put(persist[0]+56,8,EFS_FEATURE_PINS); seal(persist[0]);
    restart();
    assert(!efs_lineage(&f,out,&since) && !memcmp(out,legacy,16) && !since);
    assert(efs_lineage_current(&f,legacy) && !efs_lineage_changed(&f));
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/file",EFS_FILE) && !efs_replace(&f,"/file","x",1) &&
           !efs_commit(&f,0,0));
    assert(!efs_pin_current(&f,&pin,0,0) && !efs_target_file(&f,"/file",&target));
    restart();
    assert(efs_lineage_current(&f,legacy) && !efs_lineage_changed(&f));
    assert(!efs_checkpoint(&f));
    persist[root_block(f.active)][200]^=1;
    restart();
    assert(efs_namespace_quarantined(&f) && efs_lineage_changed(&f));
    assert(!efs_lineage_current(&f,legacy) && efs_target_stat(&f,&target,&info)==EFS_STALE);
    assert(efs_target_file(&f,"/file",&(efs_target){0})==EFS_UNSUPPORTED);
    assert(!efs_stat(&f,0,0,"/file",&info) && info.size==1 && efs_has_pin(&f,pin.gen));
    efs_set_entropy(&f,0,0);
    const unsigned ops=operation;
    assert(efs_lineage(&f,a,&since)==EFS_UNSUPPORTED);
    assert(efs_namespace_accept_surviving(&f,0,0)==EFS_UNSUPPORTED &&
           operation==ops && efs_namespace_quarantined(&f));
    efs_set_entropy(&f,zero_entropy,0);
    assert(efs_lineage(&f,a,&since)==EFS_IO && !efs_lineage_current(&f,legacy));
    efs_set_entropy(&f,host_entropy,0);
    assert(!efs_lineage(&f,a,&since) && !since && efs_lineage_current(&f,a));
    restart();
    assert(!efs_lineage_current(&f,a));
    assert(!efs_lineage(&f,b,&since) && !since && memcmp(a,b,16));
    const uint64_t survivor=efs_generation(&f);
    assert(!efs_namespace_accept_surviving(&f,0,0));
    restart();
    assert(!efs_lineage(&f,out,&since) && !memcmp(out,b,16) && since==survivor+1);
    assert(efs_generation(&f)==since && efs_has_pin(&f,pin.gen));
    assert(efs_target_stat(&f,&target,&info)==EFS_STALE);
    assert(!efs_target_file(&f,"/file",&target) && !efs_target_stat(&f,&target,&info));

    /* Lose the first publication of b by making its trees unreachable,
       leaving the superblock and a checked root header. A stuck entropy
       source must not revive b or let this failed attempt write anything. */
    break_tree(persist,f.active);
    restart();
    entropy_script stuck={.fail_after=100};
    memcpy(stuck.id.bytes,b,16);
    efs_set_entropy(&f,scripted_entropy,&stuck);
    const unsigned before=operation;
    assert(efs_lineage(&f,c,&since)==EFS_IO && !efs_lineage_current(&f,b));
    assert(efs_namespace_accept_surviving(&f,0,0)==EFS_IO &&
           operation==before && efs_namespace_quarantined(&f));
    efs_set_entropy(&f,host_entropy,0);
    assert(!efs_lineage(&f,c,&since) && !since && memcmp(a,c,16) && memcmp(b,c,16));
    assert(!efs_namespace_accept_surviving(&f,0,0));
    assert(!efs_checkpoint(&f));
    restart();
    assert(!efs_lineage(&f,out,&since) && !memcmp(out,c,16) && since==survivor+1);
    assert(efs_target_stat(&f,&target,&info)==EFS_STALE && efs_has_pin(&f,pin.gen));

    unsigned slot=f.active;
    uint8_t *root=persist[root_block(slot)], *super=persist[slot?N-1:0];
    memcpy(golden,persist,sizeof(golden));
    for(unsigned n=0;n<5;n++) {
        memcpy(persist,golden,sizeof(persist));
        if(n==0) { /* same token, incompatible start */
            put(root+R_LINEAGE_SINCE,8,survivor+2);
        } else if(n==1) { /* different token, publication not the start */
            root[R_LINEAGE]^=1;
        } else if(n==2) { /* valid bank is not allowed to lose the bit */
            put(root+28,4,EFS_NS_RANDOM128);
            memset(root+R_LINEAGE,0,24);
            put(super+56,8,EFS_FEATURE_PINS|EFS_FEATURE_NAMESPACE|EFS_FEATURE_RANDOM_IDS);
        } else if(n==3) { /* flag without the bit */
            put(super+56,8,EFS_FEATURE_PINS|EFS_FEATURE_NAMESPACE|EFS_FEATURE_RANDOM_IDS);
        } else { /* formerly reserved time field without the time flag */
            root[R_PUBLISHED]=1;
        }
        seal(root); seal(super);
        memcpy(volatile_disk,persist,sizeof(persist));
        const efs_rc rc=efs_mount(&f,dev);
        if(n<3) assert(rc==EFS_FORMAT);
        else assert(rc==EFS_OK && efs_generation(&f)==survivor+1 &&
                    efs_view_may_be_rolled_back(&f));
    }

    /* Unnamespaced recovery defers the draw on no-op commits, and a touched
       commit cannot issue even its first write without trusted entropy. */
    seeded();
    assert(!efs_checkpoint(&f));
    persist[root_block(f.active)][200]^=1;
    restart();
    assert(efs_lineage_changed(&f) && !efs_namespace_quarantined(&f));
    efs_set_entropy(&f,0,0);
    assert(!efs_begin(&f,"/") && !efs_commit(&f,0,0) && operation==0);
    assert(!efs_begin(&f,"/") && !efs_write(&f,"/work/model",0,"z",1));
    assert(efs_commit(&f,0,0)==EFS_UNSUPPORTED && operation==0 && f.editing);
    efs_discard(&f);
    puts("EFS lineage: entropy refusal, distinct recovery draws, durable start, stale targets and retained legacy pin PASS");
}

static void history_bytes(const char *path,const char *expected) {
    char data[8];
    size_t n=0;
    assert(!efs_read(&f,0,path,0,data,sizeof(data),&n));
    assert(n==strlen(expected) && !memcmp(data,expected,n));
}
static void history_seed(void) {
    efs_track_history(&f,0);
    format();
    put(persist[0]+56,8,EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE); seal(persist[0]);
    restart();
    assert(!efs_begin(&f,"/") && !efs_namespace_enable(&f) &&
           !efs_create(&f,"/work",EFS_DIR) && !efs_create(&f,"/system",EFS_DIR) &&
           !efs_create(&f,"/work/a",EFS_FILE) && !efs_create(&f,"/work/alias-me",EFS_FILE) &&
           !efs_link(&f,"/work/alias-me","/work/alias-too") &&
           !efs_create(&f,"/system/receipt",EFS_FILE) &&
           !efs_replace(&f,"/work/a","before",6) && !efs_replace(&f,"/work/alias-me","shared",6) &&
           !efs_replace(&f,"/system/receipt","orig",4) && !efs_commit(&f,0,0));
    efs_track_history(&f,1);
}
static void history_tests(void) {
    history_seed();
    efs_oid former;
    assert(!efs_identity(&f,0,0,"/work/alias-me",&former));
    assert(!efs_begin(&f,"/") && !efs_history_actor(&f,EFS_HISTORY_RESIDENT,"helper") &&
           !efs_replace(&f,"/work/a","edited",6) && !efs_unlink(&f,"/work/alias-me") &&
           !efs_unlink(&f,"/work/alias-too") && !efs_commit(&f,0,0));
    const uint64_t changed=efs_generation(&f);
    restart();
    assert(efs_generation(&f)==changed);
    assert(!efs_begin(&f,"/") && !efs_replace(&f,"/system/receipt","later",5) &&
           !efs_commit(&f,0,0));
    const uint64_t latest=efs_generation(&f);
    memcpy(golden,persist,sizeof(golden));
    restart();
    efs_history event;
    assert(efs_history_read(&f,changed,&event) && event.predecessor==changed-1 &&
           event.actor==EFS_HISTORY_RESIDENT && !strcmp(event.name,"helper"));
    assert(!efs_restore_work(&f,changed));
    const unsigned points=operation;
    restart();
    assert(efs_history_read(&f,0,&event) && event.actor==EFS_HISTORY_UNDO);
    assert(efs_generation(&f)==latest+1);
    history_bytes("/work/a","before");
    history_bytes("/system/receipt","later");
    history_bytes("/work/alias-too","shared");
    efs_oid a,b;
    assert(!efs_identity(&f,0,0,"/work/alias-me",&a) && !efs_identity(&f,0,0,"/work/alias-too",&b));
    assert(oid_eq(a,b) && !oid_eq(a,former));
    assert(!efs_restore_work(&f,latest+1));
    restart();
    history_bytes("/work/a","edited");
    history_bytes("/system/receipt","later");
    efs_info info;
    assert(efs_stat(&f,0,0,"/work/alias-me",&info)==EFS_MISSING);

    for(unsigned i=0;i<7;i++) {
        assert(!efs_begin(&f,"/") && !efs_replace(&f,"/system/receipt","later",5) &&
               !efs_commit(&f,0,0));
        restart();
    }
    assert(!efs_restore_work(&f,changed));
    for(unsigned i=0;i<5;i++) {
        assert(!efs_begin(&f,"/") && !efs_replace(&f,"/work/a","later",5) && !efs_commit(&f,0,0));
        restart();
    }
    assert(efs_restore_work(&f,changed)==EFS_STALE);
    for(unsigned mode=0;mode<3;mode++) for(unsigned cut=1;cut<=points;cut++) {
        memcpy(persist,golden,sizeof(golden)); restart();
        fail_at=cut; style=mode;
        assert(efs_restore_work(&f,changed)==EFS_IO);
        restart();
        const uint64_t gen=efs_generation(&f);
        assert(gen==latest || gen==latest+1);
        history_bytes("/system/receipt","later");
        history_bytes("/work/a",gen==latest?"edited":"before");
        assert(efs_stat(&f,0,0,"/work/alias-me",&info)==(gen==latest?EFS_MISSING:EFS_OK));
    }
    history_seed();
    efs_pin manual;
    assert(!efs_pin_current(&f,&manual,0,0) && !manual.managed);
    for(unsigned i=0;i<8;i++) {
        assert(!efs_begin(&f,"/") && !efs_replace(&f,"/work/a","before",6) &&
               !efs_commit(&f,0,0));
        restart();
    }
    assert(efs_has_pin(&f,manual.gen));
    size_t held;
    assert(!efs_read_pin(&f,&manual,"/system/receipt",0,scratch,4,&held) &&
           held==4 && !memcmp(scratch,"orig",4));
    assert(!efs_begin(&f,"/") && !efs_rename(&f,"/work/a","/system/moved") && !efs_commit(&f,0,0));
    assert(efs_restore_work(&f,efs_generation(&f))==EFS_DENIED);
    history_bytes("/system/moved","before");
    efs_track_history(&f,0);
    printf("EFS restore history: %u restart cuts, fresh restored identities, pin retirement and scoped restore PASS\n",
           3*points);
}

int main(int argc,char **argv) {
    assert(argc<=4);
    assert(efs_crc("123456789",9)==0xe3069283u);
    seeded(); restart(); check(0);
    edit();
    efs_discard(&f);
    assert(!memcmp(golden,persist,sizeof(golden)) && !operation);
    edit();
    assert(!efs_commit(&f,0,0));
    const unsigned points=operation;
    assert(points==13); /* three pages, two blocks per tree, root, superblock, two fences */
    restart(); check(1);
    unsigned failures=0;
    for(unsigned mode=0;mode<3;mode++) for(unsigned cut=1;cut<=points;cut++) {
        memcpy(persist,golden,sizeof(golden)); restart(); edit();
        fail_at=cut; style=mode;
        assert(efs_commit(&f,0,0)==EFS_IO && efs_generation(&f)==0);
        restart();
        unsigned gen=(unsigned)efs_generation(&f);
        assert(gen==2 || gen==3);
        assert(gen==2 || (mode==2 && cut==points));
        check(gen==3);
        ++failures;
    }
    warm_recovery(points);
    write_protected_mount(points);
    /* Progress on a finite disk requires reclaiming pages no longer in either generation. */
    memcpy(persist,golden,sizeof(golden)); restart();
    for(unsigned i=0;i<500;i++) {
        assert(!efs_begin(&f,"/work"));
        uint8_t v=(uint8_t)i;
        size_t n=0;
        assert(!efs_write(&f,"/work/model",0,&v,1));
        assert(!efs_commit(&f,0,0));
        restart();
        assert(efs_generation(&f)==3+i);
        assert(!efs_read(&f,0,"/work/model",0,scratch,1,&n) && n==1 && scratch[0]==v);
    }
    memcpy(persist,golden,sizeof(golden)); restart();
    malformed();
    fragmentation(); replacements(); compatibility(); reader_lease(); directory_snapshot();
    namespace_recovery(); namespace_aliased_operands();
    lineage_recovery();
    namespace_rename_bounds(); namespace_accept_surviving(argc>=3?argv[2]:0);
    namespace_accept_legacy_survivor();
    namespace_accept_refuses_sequential();
    namespace_random_ids(); namespace_random_read_lease(); retained_file_leases(); file_lease_extent_pressure();
    namespace_sequential_upgrade();
    namespace_object_target();
    namespace_bindings(argc>=2?argv[1]:0);
    timestamps(); timestamps_namespace(argc>=4?argv[3]:0);
    history_tests();
    printf("EFS resources: mount=%zu bytes; dirty descriptors=%zu, page arena=%zu bytes\n",
           sizeof(f),sizeof(f.dirty),sizeof(f.pages));
    printf("EFS host: %u power-fault cases, 500 reclaimed generations, 18000 corrupted metadata cases PASS\n",failures);
}
