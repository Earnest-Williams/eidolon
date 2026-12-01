#include "native_fs_receipt.h"
#include "../src/hash.h"

/* Version 2 ledger: an 8-byte tag, then the floor, then records of id,
   generation, digest and the wall time the receipt was staged, as UTC
   nanoseconds (0 unknown). Every ID at or below the floor is spent: it is
   reported retired unless its record is retained. Version 1 ledgers (no
   floor, 48-byte records, no time) are still read; the next write rewrites
   the whole ledger as version 2 with unknown times for them.

   Rollback fence. A view that may have rolled back (newer_lost) lost at
   most one publication, the next generation, and a publication stages at
   most one receipt. A staged ID must lie in (bound, bound+NF_RECEIPT_WINDOW],
   bound being the larger of the newest key and the floor, so the lost ID,
   if any, lies in that window above the surviving bound. While rolled back
   the window is reported as spent, and the first publication that
   overwrites the lost bank raises the floor over it on disk (staging does
   so itself; otherwise nf_receipt_fence joins the draft). The lost IDs
   then stay unknown, never absent, across reboots, and can never be reused.
   A version 1 ledger predates the window, so its lost ID is unbounded:
   rolling one back spends every ID. */
enum { TAG=8, HEADER=16, RECORD_V1=48, RECORD=56, CAPACITY=64 };
#define RECEIPTS "/system/native-fs-receipts"
static const uint8_t tag_v1[TAG]={'E','I','D','N','F','S','1',0};
static const uint8_t tag[TAG]={'E','I','D','N','F','S','2',0};
/* Resident-only, one sequential controller. Not exposed as a worker path.
   Held in version 2 form; raw holds the file as read. */
static uint8_t table[HEADER+CAPACITY*RECORD], raw[HEADER+CAPACITY*RECORD];
static size_t used;

static void copy(void *dst,const void *src,size_t n) {
    volatile uint8_t *d=dst; const uint8_t *s=src;
    for(size_t i=0;i<n;i++) d[i]=s[i];
}
static int equal(const uint8_t *a,const uint8_t *b,size_t n) {
    for(size_t i=0;i<n;i++) if(a[i]!=b[i]) return 0;
    return 1;
}
static uint64_t get(const uint8_t *p) {
    uint64_t n=0;
    for(unsigned i=0;i<8;i++) n|=(uint64_t)p[i]<<(8*i);
    return n;
}
static void put(uint8_t *p,uint64_t n) {
    for(unsigned i=0;i<8;i++) p[i]=(uint8_t)(n>>(8*i));
}
void nf_digest(uint8_t digest[32],const ei_request *q) {
    /* Hash the ordered mutations, not compiler padding or unused request data. */
    static uint8_t record[8+32+24+EI_PATH+EI_DATA]; /* one resident dispatcher */
    copy(record,"NFSREQ01",8); copy(record+8,digest,32);
    put(record+40,q->op); put(record+48,q->op==EI_WRITE_AT?q->offset:0);
    unsigned len=0,n=(q->op==EI_WRITE || q->op==EI_WRITE_AT)?q->n:0;
    while(len<EI_PATH && q->path[len] && (q->op==EI_WRITE || q->op==EI_WRITE_AT || q->op==EI_MKDIR)) ++len;
    put(record+56,len);
    copy(record+64,q->path,len);
    copy(record+64+len,q->bytes,n);
    tw_hash(record,64+len+n,digest);
}
void nf_target_digest(uint8_t digest[32],const efs_target *target,
                      unsigned op,uint64_t offset,const void *data,size_t n) {
    /* Independent domain from ordered legacy path mutations. A name, handle
       and grant generation may all change before an authorized replay. */
    static uint8_t record[80+EI_DATA];
    copy(record,"NFSCAP01",8);
    copy(record+8,target->volume,16);
    copy(record+24,target->root.bytes,16);
    copy(record+40,target->object.bytes,16);
    put(record+56,op==EI_CAP_WRITE?1:2);
    put(record+64,offset);
    put(record+72,n);
    copy(record+80,data,n);
    tw_hash(record,80+n,digest);
}
int nf_target_writable(const efs *fs,const efs_target *target) {
    /* The resident's receipt ledger must not be writable by a worker,
       even if a controller has made another binding to the same object. */
    efs_target ledger;
    int rc=efs_target_file(fs,RECEIPTS,&ledger);
    return rc==EFS_MISSING || (rc==EFS_OK && !equal(ledger.object.bytes,target->object.bytes,16));
}
static uint64_t fenced(uint64_t bound,int legacy) {
    return legacy || bound>UINT64_MAX-NF_RECEIPT_WINDOW?UINT64_MAX:bound+NF_RECEIPT_WINDOW;
}
static void reset(uint64_t floor) { copy(table,tag,TAG); put(table+TAG,floor); used=HEADER; }
/* Load the committed (work 0) or draft (work 1) ledger into table. bound
   receives the larger of the floor and the newest key; legacy is set for a
   version 1 ledger. A missing ledger is empty. */
static unsigned load(efs *fs,unsigned work,uint64_t *bound,int *legacy) {
    *bound=0; *legacy=0; reset(0);
    const uint64_t current=efs_generation(fs);
    if(!current) return NF_RECEIPT_STORAGE;
    efs_info info;
    int rc=efs_stat(fs,work,0,RECEIPTS,&info);
    if(rc==EFS_MISSING) return NF_RECEIPT_OK;
    size_t got=0;
    if(rc || info.kind!=EFS_FILE || info.size<TAG || info.size>sizeof(raw) ||
       efs_read(fs,work,RECEIPTS,0,raw,(size_t)info.size,&got) || got!=info.size)
        return NF_RECEIPT_STORAGE;
    const int v1=equal(raw,tag_v1,TAG);
    const size_t width=v1?RECORD_V1:RECORD, first=v1?TAG:HEADER;
    if((!v1 && !equal(raw,tag,TAG)) || got<first || (got-first)%width ||
       (got-first)/width>CAPACITY) return NF_RECEIPT_STORAGE;
    *legacy=v1;
    reset(v1?0:get(raw+TAG));
    for(size_t at=first;at<got;at+=width,used+=RECORD) {
        copy(table+used,raw+at,RECORD_V1);
        if(v1) put(table+used+RECORD_V1,0);
        else copy(table+used+RECORD_V1,raw+at+RECORD_V1,8);
    }
    uint64_t prev=0,top=0;
    /* A draft holds at most the one record staged for the next generation. */
    for(size_t i=HEADER;i<used;i+=RECORD) {
        uint64_t key=get(table+i), gen=get(table+i+8);
        if(key<=top || gen<=prev || gen>current+work) return NF_RECEIPT_STORAGE;
        top=key; prev=gen;
    }
    const uint64_t floor=get(table+TAG);
    *bound=top>floor?top:floor;
    return NF_RECEIPT_OK;
}
unsigned nf_receipt(efs *fs,uint64_t id,const uint8_t *digest,uint64_t *generation,uint64_t *highest,
                    uint64_t *time) {
    *highest=*generation=0;
    if(time) *time=0;
    int legacy;
    unsigned rc=load(fs,0,highest,&legacy);
    if(rc) return rc;
    /* While the view may have rolled back, the window above the surviving
       bound may hold the lost receipt: spent, and its outcome unknown. */
    if(efs_view_may_be_rolled_back(fs)) *highest=fenced(*highest,legacy);
    size_t found=0;
    for(size_t i=HEADER;i<used;i+=RECORD) if(get(table+i)==id) found=i;
    /* The bound is the durable high-water mark. A gap below it is also
       ineligible, whether or not it ever executed. */
    if(!found) return id && id<=*highest?NF_RECEIPT_RETIRED:NF_RECEIPT_ABSENT;
    if(digest && !equal(digest,table+found+16,32)) return NF_RECEIPT_CONFLICT;
    *generation=get(table+found+8);
    if(time) *time=get(table+found+RECORD_V1);
    return NF_RECEIPT_OK;
}
/* This fixed resident-owned path joins the sealed draft atomically.
   No broader scope is ever passed to the worker or retained on return. */
static int write_ledger(efs *fs,size_t n) {
    int err=efs_create(fs,"/system",EFS_DIR);
    if(!err || err==EFS_EXISTS) err=efs_create(fs,RECEIPTS,EFS_FILE);
    if(!err || err==EFS_EXISTS) err=efs_replace(fs,RECEIPTS,table,n);
    return err;
}
unsigned nf_receipt_stage(efs *fs,uint64_t id,const uint8_t digest[32],uint64_t time) {
    uint64_t gen=0,highest=0;
    unsigned rc=nf_receipt(fs,id,digest,&gen,&highest,0);
    if(rc!=NF_RECEIPT_ABSENT) return rc;
    if(!id || id<=highest || id-highest>NF_RECEIPT_WINDOW || efs_generation(fs)==UINT64_MAX)
        return NF_RECEIPT_LIMIT;
    /* Persist the bound, fence included, so it survives rotation and the
       loss of the newer bank that may have prompted it. */
    put(table+TAG,highest);
    if(used==sizeof(table)) {
        /* The forward copy is safe here: destination precedes source.
           This only modifies staging RAM; the old ledger remains live
           until the new data and the rotated ledger publish together. */
        copy(table+HEADER,table+HEADER+RECORD,(CAPACITY-1)*RECORD);
        used-=RECORD;
    }
    if(used>sizeof(table)-RECORD) return NF_RECEIPT_STORAGE;
    put(table+used,id); put(table+used+8,efs_generation(fs)+1); copy(table+used+16,digest,32);
    put(table+used+RECORD_V1,time);
    char scope[EFS_PATH];
    copy(scope,fs->scope,sizeof(scope));
    fs->scope[0]='/'; fs->scope[1]=0;
    int err=write_ledger(fs,used+RECORD);
    copy(fs->scope,scope,sizeof(scope));
    return !err?NF_RECEIPT_OK:err==EFS_LIMIT?NF_RECEIPT_LIMIT:NF_RECEIPT_STORAGE;
}
int nf_receipt_fence(void *ctx) {
    efs *fs=ctx;
    if(!efs_view_may_be_rolled_back(fs)) return EFS_OK;
    char scope[EFS_PATH];
    copy(scope,fs->scope,sizeof(scope));
    fs->scope[0]='/'; fs->scope[1]=0;
    uint64_t bound,draft;
    int legacy,err=EFS_OK;
    /* An unreadable surviving ledger bounds nothing: spend every ID. */
    const uint64_t floor=load(fs,0,&bound,&legacy)?UINT64_MAX:fenced(bound,legacy);
    if(load(fs,1,&draft,&legacy)) reset(floor);
    if(draft<floor || legacy) { put(table+TAG,floor); err=write_ledger(fs,used); }
    copy(fs->scope,scope,sizeof(scope));
    return err;
}
