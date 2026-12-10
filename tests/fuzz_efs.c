/* EidolonFS metadata fuzzer. Build a small volume with every feature (pins,
 * recyclable pins, random IDs, times, crash area, aliases, renames,
 * fragmented files), then mutate its metadata blocks: superblocks, root
 * headers, pin descriptors and archives, index and leaf blocks. Most
 * mutations are made checksum-valid all the way up, so the reader's content
 * checks, not only its checksums, decide. Whatever mounts must satisfy the
 * invariants below, survive reads, leases, edits and commits, and remount.
 *
 *   fuzz_efs [checksum-valid mutations] [seed]
 *
 * Run under AddressSanitizer and UndefinedBehaviorSanitizer. */
#define _POSIX_C_SOURCE 200809L
#include "efs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { N=900, R_PTRS=144, R_COUNTS=128 };
static uint8_t disk[N][EFS_BLOCK], base[N][EFS_BLOCK];
static efs f;
static uint8_t buf[1<<20];
static uint64_t targets[N];
static unsigned ntargets, bad;
static const unsigned tree_base[EFS_TREES]={0,EFS_BIND_LEAVES,EFS_BIND_LEAVES+EFS_OBJECT_LEAVES};

static void put(uint8_t *d,unsigned n,uint64_t x) { for(unsigned i=0;i<n;i++) d[i]=(uint8_t)(x>>(8*i)); }
static uint64_t get(const uint8_t *d,unsigned n) {
    uint64_t x=0;
    for(unsigned i=0;i<n;i++) x|=(uint64_t)d[i]<<(8*i);
    return x;
}
static void seal(uint8_t *d) { put(d+4092,4,efs_crc(d,4092)); }
static int rd(void *c,uint64_t n,void *p) { (void)c; if(n>=N) abort(); memcpy(p,disk[n],EFS_BLOCK); return 1; }
static int wr(void *c,uint64_t n,const void *p) { (void)c; if(n>=N) abort(); memcpy(disk[n],p,EFS_BLOCK); return 1; }
static int fl(void *c) { (void)c; return 1; }
static efs_device dev={0,N,rd,wr,fl};
static uint32_t rng=12345;
static uint32_t rw(void) { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng; }
static int ent(void *c,uint8_t id[16]) { (void)c; for(int i=0;i<16;i++) id[i]=(uint8_t)rw(); return 1; }
static uint64_t clk(void *c) { (void)c; return 1700000000000000000ull; }
static void must(int x,const char *w) { if(!x) { fprintf(stderr,"setup failed: %s\n",w); exit(2); } }

static void add_target(uint64_t b) {
    for(unsigned i=0;i<ntargets;i++) if(targets[i]==b) return;
    targets[ntargets++]=b;
}
static void add_layout(const efs_head *r) {
    if(!r->gen) return;
    for(unsigned t=0;t<EFS_TREES;t++) {
        for(unsigned i=0;i<r->layout.nindex[t];i++) add_target(r->layout.index[t][i].block);
        for(unsigned i=0;i<r->layout.nleaf[t];i++) add_target(r->layout.leaf[tree_base[t]+i].block);
    }
}
static void build(void) {
    memset(disk,0,sizeof(disk));
    memcpy(disk[0],"EIDFS003",8);
    put(disk[0]+8,4,3); disk[0][64]=0x35; put(disk[0]+12,4,EFS_BLOCK); put(disk[0]+16,8,N);
    put(disk[0]+24,8,1); put(disk[0]+32,8,1); put(disk[0]+56,8,EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE); seal(disk[0]);
    memcpy(disk[1],"EFSROOT3",8); put(disk[1]+8,8,1); put(disk[1]+32,8,2); seal(disk[1]);
    must(efs_mount(&f,dev)==EFS_OK,"mount");
    efs_set_entropy(&f,ent,0); efs_set_clock(&f,clk,0);
    must(!efs_begin(&f,"/"),"b0");
    must(!efs_crash_enable(&f),"crash");
    must(!efs_commit(&f,0,0),"c0");
    must(!efs_begin(&f,"/"),"begin");
    must(!efs_namespace_enable(&f),"ns");
    must(!efs_times_enable(&f),"times");
    must(!efs_create(&f,"/a",EFS_DIR),"a");
    must(!efs_create(&f,"/a/b",EFS_DIR),"b");
    for(unsigned i=0;i<sizeof(buf);i++) buf[i]=(uint8_t)(i*7+3);
    must(!efs_create(&f,"/a/f1",EFS_FILE),"f1");
    must(!efs_write(&f,"/a/f1",0,buf,40000),"w1");
    must(!efs_create(&f,"/a/b/f2",EFS_FILE),"f2");
    must(!efs_write(&f,"/a/b/f2",5,buf,9000),"w2");
    must(!efs_create(&f,"/top",EFS_FILE),"top");
    must(!efs_commit(&f,0,0),"c1");
    /* Enough names to span several binding and object leaves. */
    for(unsigned i=0;i<70;i++) {
        char path[32];
        if(!(i%30)) must(!efs_begin(&f,"/"),"names begin");
        snprintf(path,sizeof(path),"/a/b/n%03u",i);
        must(!efs_create(&f,path,EFS_FILE) && !efs_write(&f,path,0,buf+i,1+i%9),"names");
        if(i%30==29 || i==69) must(!efs_commit(&f,0,0),"names commit");
    }
    for(int g=0;g<6;g++) {
        must(!efs_begin(&f,"/"),"b2");
        for(int j=0;j<20;j++) { uint8_t m=(uint8_t)j; must(!efs_write(&f,"/a/f1",(uint64_t)(j*2)*4096+g,&m,1),"frag"); }
        must(!efs_commit(&f,0,0),"c2");
    }
    must(!efs_begin(&f,"/"),"b3");
    must(!efs_link(&f,"/a/f1","/a/alias"),"link");
    must(!efs_rename(&f,"/top","/a/top2"),"rename");
    must(!efs_commit(&f,0,0),"c3");
    efs_pin pin; must(!efs_pin_current(&f,&pin,0,0),"pin");
    must(!efs_begin(&f,"/"),"b4");
    must(!efs_replace(&f,"/a/b/f2","hello",5),"replace");
    must(!efs_commit(&f,0,0),"c4");
    memcpy(base,disk,sizeof(disk));
    /* Mutation targets: superblocks, root headers, pin areas, every tree block. */
    add_target(0); add_target(N-1); add_target(1); add_target(2);
    for(uint64_t b=N-1-EFS_PIN_SPAN;b<N-1;b++) add_target(b);
    add_layout((const efs_head *)&f.cur); add_layout(&f.prev);
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) add_layout(&f.archived[i]);
}
/* Make every reachable tree block checksum-valid again, children first, so
   that a mutation is judged on its content. */
static void repair_root(uint64_t root) {
    uint8_t *r=disk[root];
    if(memcmp(r,"EFSROOT3",8)) return;
    unsigned at=0;
    for(unsigned t=0;t<EFS_TREES;t++) {
        const unsigned n=(unsigned)get(r+R_COUNTS+4*t,4);
        for(unsigned i=0;i<n && i<EFS_INDEX_MAX && R_PTRS+16*(at+1)<=4092;i++,at++) {
            const uint64_t ib=get(r+R_PTRS+16*at,8);
            if(ib<EFS_FIRST_DATA || ib>=N || memcmp(disk[ib],"EFSINDX3",8)) continue;
            uint8_t *index=disk[ib];
            const unsigned kids=(unsigned)get(index+16,4);
            for(unsigned k=0;k<kids && k<EFS_PTR_PER_INDEX;k++) {
                const uint64_t lb=get(index+32+16*k,8);
                if(lb<EFS_FIRST_DATA || lb>=N || memcmp(disk[lb],"EFS",3)) continue;
                seal(disk[lb]);
                put(index+32+16*k+8,4,get(disk[lb]+4092,4));
            }
            seal(index);
            put(r+R_PTRS+16*at+8,4,get(index+4092,4));
        }
    }
    seal(r);
}
/* Nothing a mounted root names may share a block: runs of different
   objects, runs of one object, and metadata blocks. */
static void invariants(unsigned it,const efs_root *r) {
    if(!r->gen) return;
    static uint8_t owner[N];
    memset(owner,0,sizeof(owner));
    for(unsigned o=0;o<r->nobj;o++) {
        const efs_object *a=&r->objects[o];
        if(a->first+a->nr>r->nrun) { fprintf(stderr,"it %u: object %u runs out of table\n",it,o); bad++; continue; }
        const uint64_t pages=(a->size+4095)/4096;
        for(unsigned k=a->first;k<a->first+a->nr;k++) {
            const efs_run *x=&r->runs[k];
            if(x->physical<EFS_FIRST_DATA || x->physical+x->count>N-1 || !x->count) {
                fprintf(stderr,"it %u: run %u out of range\n",it,k); bad++; continue;
            }
            if((uint64_t)x->logical+x->count>pages) { fprintf(stderr,"it %u: run %u beyond size\n",it,k); bad++; }
            for(uint64_t b=x->physical;b<x->physical+x->count;b++) {
                if(owner[b]) { fprintf(stderr,"it %u: block %llu shared\n",it,(unsigned long long)b); bad++; }
                owner[b]=1;
            }
        }
    }
    for(unsigned t=0;t<EFS_TREES;t++) {
        for(unsigned i=0;i<r->layout.nindex[t]+r->layout.nleaf[t];i++) {
            const uint64_t b=i<r->layout.nindex[t]?r->layout.index[t][i].block:
                r->layout.leaf[tree_base[t]+i-r->layout.nindex[t]].block;
            if(b<EFS_FIRST_DATA || b>=N-1 || owner[b]) { fprintf(stderr,"it %u: metadata block %llu shared or out of range\n",it,(unsigned long long)b); bad++; continue; }
            owner[b]=2;
        }
    }
    if(r->nobj>r->n) { fprintf(stderr,"it %u: more objects than names\n",it); bad++; }
}
/* Every retained root, decoded again from disk as a reader would. */
static void check_all(unsigned it) {
    uint64_t gens[2+EFS_PIN_COUNT]={f.cur.gen,f.prev.gen};
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) gens[2+i]=f.archived[i].gen;
    for(unsigned i=0;i<2+EFS_PIN_COUNT;i++) if(gens[i]) {
        const efs_root *r=efs_retained_root(&f,gens[i]);
        if(!r) { fprintf(stderr,"it %u: retained generation %llu unreadable\n",it,(unsigned long long)gens[i]); bad++; continue; }
        invariants(it,r);
    }
}
static char paths[EFS_ENTRIES][EFS_PATH];
static void exercise(void) {
    efs_entry_info e;
    unsigned np=0;
    for(unsigned i=0;i<EFS_ENTRIES && efs_entry(&f,0,i,&e);i++) memcpy(paths[np++],e.path,EFS_PATH);
    for(unsigned i=0;i<np;i++) {
        efs_info info; paths[i][EFS_PATH-1]=0;
        if(efs_stat(&f,0,0,paths[i],&info) || info.kind!=EFS_FILE) continue;
        uint64_t pos=0; size_t got=0;
        while(pos<info.size && pos<(1u<<22)) {
            if(efs_read(&f,0,paths[i],pos,buf,sizeof(buf),&got) || !got) break;
            pos+=got;
        }
        uint64_t s; efs_info li;
        if(!efs_lease_open(&f,paths[i],&s,&li)) { efs_lease_read(&f,s,0,buf,4096,&got); efs_lease_close(&f,s); }
    }
    uint64_t snapshot;
    if(!efs_snapshot_open(&f,"/a",&snapshot)) efs_lease_close(&f,snapshot);
    if(!efs_begin(&f,"/")) {
        for(unsigned i=0;i<np;i++) efs_write(&f,paths[i],rw()%70000,"zz",2);
        efs_create(&f,"/newfile",EFS_FILE); efs_write(&f,"/newfile",0,buf,20000);
        if(np) efs_unlink(&f,paths[rw()%np]);
        if(np>1) efs_rename(&f,paths[rw()%np],"/moved");
        efs_commit(&f,0,0);
        if(f.editing) efs_discard(&f);
    }
    efs_checkpoint(&f);
    if(efs_history_enabled(&f)) efs_restore_work(&f,efs_generation(&f));
}
int main(int argc,char **argv) {
    /* The count is of checksum-valid mutations: those resealed through the
       tree so that mount gets past the checksums to the structure. */
    const unsigned want=argc>1?(unsigned)atoi(argv[1]):20000;
    if(argc>2) rng=(uint32_t)strtoul(argv[2],0,10)|1;
    build();
    unsigned ok=0,deep=0,it=0;
    for(;deep<want;it++) {
        memcpy(disk,base,sizeof(disk));
        const unsigned nb=1+rw()%3;
        for(unsigned k=0;k<nb;k++) {
            const uint64_t blk=targets[rw()%ntargets];
            const unsigned nm=1+rw()%6;
            for(unsigned m=0;m<nm;m++) {
                unsigned off=rw()%4092;
                if(rw()%3==0) { /* a plausible integer */
                    uint64_t v;
                    switch(rw()%6) {
                    case 0: v=0; break; case 1: v=N; break; case 2: v=N-1; break;
                    case 3: v=UINT32_MAX; break; case 4: v=targets[rw()%ntargets]; break;
                    default: v=rw()%1000;
                    }
                    const unsigned w=1u<<(rw()%4);
                    if(off+w>4092) off=4092-w;
                    put(disk[blk]+off,w,v);
                } else disk[blk][off]^=(uint8_t)(rw()|1);
            }
            if(rw()%8) seal(disk[blk]);
        }
        if(rw()%8) {
            ++deep;
            repair_root(1); repair_root(2);
            for(unsigned p=0;p<EFS_PIN_COUNT;p++) repair_root(N-1-EFS_PIN_SPAN+p*EFS_PIN_STRIDE+2);
        }
        memset(&f,0,sizeof(f));
        if(efs_mount(&f,dev)==EFS_OK) {
            ok++; check_all(it); efs_set_entropy(&f,ent,0); efs_track_history(&f,1); exercise();
            memset(&f,0,sizeof(f));
            if(efs_mount(&f,dev)==EFS_OK) { check_all(it); efs_set_entropy(&f,ent,0); exercise(); }
        }
    }
    printf("EFS fuzz: %u mutations (%u checksum-valid through the tree), %u mounted, %u invariant failures %s\n",
           it,deep,ok,bad,bad?"FAIL":"PASS");
    return bad!=0;
}
