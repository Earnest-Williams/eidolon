#include "native_fs_receipt.h"
#include "../src/hash.h"

/* V3 adds the lineage to the v2 id, generation, digest and UTC time.
   V1 and v2 records are in L0; v1 also has unknown time. */
enum { HEADER=8, TIME_AT=48, LINEAGE_AT=56, RECORD=72, CAPACITY=64 };
#define RECEIPTS "/system/native-fs-receipts"
static const uint8_t tag_v1[HEADER]={'E','I','D','N','F','S','1',0};
static const uint8_t tag_v2[HEADER]={'E','I','D','N','F','S','2',0};
static const uint8_t tag[HEADER]={'E','I','D','N','F','S','3',0};
/* Resident-only, one sequential controller. Not exposed as a worker path.
   Held in version 3 form; raw holds the file as read. */
static uint8_t table[HEADER+CAPACITY*RECORD], raw[HEADER+CAPACITY*RECORD];
static size_t used;
_Static_assert(sizeof(table)==NF_LEDGER_BYTES,"the header names the ledger size");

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
       and grant generation may all change before an authorized replay.
       The data is hashed on its own first: a launch draft can be far larger
       than one mailbox (EFS_RAM_PAGES blocks), and the record stays fixed. */
    uint8_t record[80+32];
    tw_hash(data,(unsigned)n,record+80);
    copy(record,"NFSCAP02",8);
    copy(record+8,target->volume,16);
    copy(record+24,target->root.bytes,16);
    copy(record+40,target->object.bytes,16);
    put(record+56,op==EI_CAP_WRITE?1:2);
    put(record+64,offset);
    put(record+72,n);
    tw_hash(record,sizeof(record),digest);
}
void nf_dir_seed(uint8_t digest[32],const efs_target *target,const char *anchor,unsigned working_copy) {
    uint8_t record[64+EFS_PATH];
    copy(record,working_copy?"NFSWSP01":"NFSDIR01",8);
    copy(record+8,target->volume,16);
    copy(record+24,target->root.bytes,16);
    copy(record+40,target->object.bytes,16);
    size_t start=56,n=0;
    /* A working copy is an edit over a particular base. An identical log
       from a later base is another request, not the old receipt. */
    if(working_copy) { put(record+56,target->minimum_generation); start+=8; }
    while(anchor[n]) ++n;
    copy(record+start,anchor,n);
    tw_hash(record,start+n,digest);
}
void nf_dir_digest(uint8_t digest[32],unsigned op,const char *name,const void *data,size_t n) {
    static uint8_t record[64+EI_PATH+EI_DATA];
    copy(record,"NFSDOP01",8); copy(record+8,digest,32);
    /* Stable operation tags for a digest stored on disk, not IPC enum ordinals. */
    put(record+40,op==EI_DIR_CREATE?1:op==EI_DIR_REPLACE?2:op==EI_DIR_RENAME?3:0);
    put(record+48,n);
    size_t len=0;
    while(name[len]) ++len;
    put(record+56,len);
    copy(record+64,name,len);
    copy(record+64+len,data,n);
    tw_hash(record,64+len+n,digest);
}
int nf_target_writable(const efs *fs,const efs_target *target) {
    /* The resident's receipt ledger must not be writable by a worker,
       even if a controller has made another binding to the same object. */
    efs_target ledger;
    int rc=efs_target_file(fs,RECEIPTS,&ledger);
    return rc==EFS_MISSING || (rc==EFS_OK && !equal(ledger.object.bytes,target->object.bytes,16));
}
unsigned nf_receipt(efs *fs,const uint8_t lineage[16],uint64_t id,const uint8_t *digest,uint64_t *generation,uint64_t *highest,
                    uint64_t *time) {
    *highest=*generation=0; used=0;
    if(time) *time=0;
    const uint64_t current=efs_generation(fs);
    if(!current) return NF_RECEIPT_STORAGE;
    efs_info info;
    int rc=efs_stat(fs,0,0,RECEIPTS,&info);
    if(rc==EFS_MISSING) { copy(table,tag,HEADER); used=HEADER; return NF_RECEIPT_ABSENT; }
    size_t got=0;
    if(rc || info.kind!=EFS_FILE || info.size<HEADER || info.size>sizeof(raw) ||
       efs_read(fs,0,RECEIPTS,0,raw,(size_t)info.size,&got) || got!=info.size)
        return NF_RECEIPT_STORAGE;
    const size_t width=equal(raw,tag_v1,HEADER)?TIME_AT:
        equal(raw,tag_v2,HEADER)?LINEAGE_AT:equal(raw,tag,HEADER)?RECORD:0;
    if(!width || (got-HEADER)%width || (got-HEADER)/width>CAPACITY)
        return NF_RECEIPT_STORAGE;
    copy(table,tag,HEADER); used=HEADER;
    for(size_t at=HEADER;at<got;at+=width,used+=RECORD) {
        copy(table+used,raw+at,width);
        for(size_t i=width;i<RECORD;i++) table[used+i]=0;
    }
    size_t found=0;
    uint64_t prev=0;
    for(size_t i=HEADER;i<used;i+=RECORD) {
        uint64_t key=get(table+i), gen=get(table+i+8);
        if(key<=*highest || gen<=prev || gen>current) return NF_RECEIPT_STORAGE;
        *highest=key; prev=gen;
        if(key==id && equal(table+i+LINEAGE_AT,lineage,16)) found=i;
    }
    /* The newest retained key is the durable high-water mark. A gap
       below it is also ineligible, whether or not it ever executed. */
    if(!found) return id && id<=*highest?NF_RECEIPT_RETIRED:NF_RECEIPT_ABSENT;
    if(digest && !equal(digest,table+found+16,32)) return NF_RECEIPT_CONFLICT;
    *generation=get(table+found+8);
    if(time) *time=get(table+found+TIME_AT);
    return NF_RECEIPT_OK;
}
unsigned nf_receipt_stage(efs *fs,const uint8_t lineage[16],uint64_t id,const uint8_t digest[32],uint64_t time) {
    if(!efs_lineage_current(fs,lineage)) return NF_RECEIPT_STALE;
    uint64_t gen=0,highest=0;
    unsigned rc=nf_receipt(fs,lineage,id,digest,&gen,&highest,0);
    if(rc==NF_RECEIPT_RETIRED) return NF_RECEIPT_LIMIT;
    if(rc!=NF_RECEIPT_ABSENT) return rc;
    if(!id || id<=highest || efs_generation(fs)==UINT64_MAX) return NF_RECEIPT_LIMIT;
    if(used==sizeof(table)) {
        /* The forward copy is safe here: destination precedes source.
           This only modifies staging RAM; the old ledger remains live
           until the new data and the rotated ledger publish together. */
        copy(table+HEADER,table+HEADER+RECORD,(CAPACITY-1)*RECORD);
        used-=RECORD;
    }
    if(used>sizeof(table)-RECORD) return NF_RECEIPT_STORAGE;
    put(table+used,id); put(table+used+8,efs_generation(fs)+1); copy(table+used+16,digest,32);
    put(table+used+TIME_AT,time); copy(table+used+LINEAGE_AT,lineage,16);
    /* This fixed resident-owned path joins the sealed draft atomically.
       No broader scope is ever passed to the worker or retained on return. */
    char scope[EFS_PATH];
    copy(scope,fs->scope,sizeof(scope));
    fs->scope[0]='/'; fs->scope[1]=0;
    int err=efs_create(fs,"/system",EFS_DIR);
    if(!err || err==EFS_EXISTS) err=efs_create(fs,RECEIPTS,EFS_FILE);
    if(!err || err==EFS_EXISTS) err=efs_replace_reserved(fs,RECEIPTS,table,used+RECORD);
    copy(fs->scope,scope,sizeof(scope));
    return !err?NF_RECEIPT_OK:err==EFS_LIMIT?NF_RECEIPT_LIMIT:NF_RECEIPT_STORAGE;
}
