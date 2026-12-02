#include "broker_files.h"
#include "../src/hash.h"
#include "../src/lifecycle.h"

#ifdef EIDOLON_BROKER_MULTI
#define REGISTRY "/system/broker-client-namespaces"
enum { LANES=2, OLD_RECORD=56, RECORD=72, SCOPE_BYTES=8 };
static const char root[LANES][SCOPE_BYTES]={"/work/a","/work/b"};
static const char *const receipts[LANES]={"/system/broker-receipts-a","/system/broker-receipts-b"};
static uint64_t namespaces[LANES];
static const uint8_t namespace_tag[8]={'E','I','D','B','N','S','1',0};
static const uint8_t old_tag[8]={'E','I','D','B','F','S','2',0};
static const uint8_t tag[8]={'E','I','D','B','F','S','4',0};
#else
enum { LANES=1, OLD_RECORD=48, RECORD=64, SCOPE_BYTES=6 };
static const char root[LANES][SCOPE_BYTES]={"/work"};
static const char *const receipts[LANES]={"/system/broker-file-receipts"};
static const uint8_t old_tag[8]={'E','I','D','B','F','S','1',0};
static const uint8_t tag[8]={'E','I','D','B','F','S','3',0};
#endif
enum { RECEIPT_LIMIT=64, HANDLES=8, FILE_LIMIT=65535 };
static uint8_t ledger[8+RECORD*RECEIPT_LIMIT];
static struct { uint64_t epoch,id; char path[EFS_PATH]; } handles[LANES][HANDLES];
static uint64_t issued;
_Static_assert(B_PATH==EFS_PATH,"path ABI");

static void copy(void *out,const void *in,size_t n) {
    volatile uint8_t *d=out; const uint8_t *s=in;
    while(n--) *d++=*s++;
}
static int equal(const void *a,const void *b,size_t n) {
    const uint8_t *p=a,*q=b;
    while(n--) if(*p++!=*q++) return 0;
    return 1;
}
static size_t length(const char *s,size_t cap) {
    size_t n=0;
    while(n<cap && s[n]) ++n;
    return n;
}
static uint64_t get(const uint8_t *p) {
    uint64_t v=0;
    for(unsigned i=0;i<8;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static void put(uint8_t *p,uint64_t v) {
    for(unsigned i=0;i<8;i++) p[i]=(uint8_t)(v>>(8*i));
}
#ifdef EIDOLON_BROKER_MULTI
static int read_namespaces(efs *fs,uint64_t next[LANES]) {
    uint8_t raw[24];
    size_t n=0;
    efs_info info;
    int rc=efs_stat(fs,0,0,REGISTRY,&info);
    if(rc==EFS_MISSING) { next[0]=1; next[1]=1; return 1; }
    if(rc || info.kind!=EFS_FILE || info.size!=sizeof(raw) ||
       efs_read(fs,0,REGISTRY,0,raw,sizeof(raw),&n) || n!=sizeof(raw) ||
       !equal(raw,namespace_tag,8) || !get(raw+8) || !get(raw+16)) return 0;
    next[0]=get(raw+8); next[1]=get(raw+16);
    return 1;
}
int bf_init(efs *fs) { return read_namespaces(fs,namespaces); }
int bf_same_namespaces(efs *fs) {
    uint64_t next[LANES];
    return read_namespaces(fs,next) && next[0]==namespaces[0] && next[1]==namespaces[1];
}
uint64_t bf_namespace(unsigned lane) { return namespaces[lane]; }
unsigned bf_new_namespace(efs *fs,unsigned lane) {
    if(namespaces[lane]==UINT64_MAX) return B_LIMIT;
    uint8_t raw[24];
    copy(raw,namespace_tag,8);
    for(unsigned i=0;i<LANES;i++) put(raw+8+8*i,namespaces[i]+(i==lane));
    int rc=efs_begin(fs,"/system");
    if(rc) return B_STORAGE;
    rc=efs_create(fs,REGISTRY,EFS_FILE);
    if(rc==EFS_EXISTS) rc=EFS_OK;
    if(!rc) rc=efs_replace(fs,REGISTRY,raw,sizeof(raw));
    if(rc) efs_discard(fs);
    return rc?B_STORAGE:B_OK;
}
#endif
void bf_revoke(unsigned lane) {
    for(unsigned i=0;i<HANDLES;i++) handles[lane][i].epoch=0;
}
static uint64_t key_space(unsigned lane) {
#ifdef EIDOLON_BROKER_MULTI
    return namespaces[lane];
#else
    (void)lane; return 0;
#endif
}
static int load(efs *fs,unsigned lane,size_t *n) {
    *n=0;
    efs_info info;
    const char *path=receipts[lane];
    int rc=efs_stat(fs,0,0,path,&info);
    if(rc==EFS_MISSING) { copy(ledger,tag,8); *n=8; return 1; }
    if(rc || info.kind!=EFS_FILE || info.size<8 || info.size>sizeof(ledger) ||
       efs_read(fs,0,path,0,ledger,(size_t)info.size,n) || *n!=info.size) return 0;
    const size_t width=equal(ledger,tag,8)?RECORD:equal(ledger,old_tag,8)?OLD_RECORD:0;
    if(!width || (*n-8)%width || (*n-8)/width>RECEIPT_LIMIT) return 0;
    const size_t count=(*n-8)/width;
    if(width!=RECORD) {
        /* Expand backwards because source and destination overlap. */
        for(size_t i=count;i>0;i--) {
            uint8_t *out=ledger+8+(i-1)*RECORD;
            const uint8_t *in=ledger+8+(i-1)*width;
            for(size_t j=width;j>0;j--) out[j-1]=in[j-1];
            for(size_t j=width;j<RECORD;j++) out[j]=0;
        }
        copy(ledger,tag,8);
    }
    *n=8+count*RECORD;
    for(size_t i=8;i<*n;i+=RECORD) {
        uint64_t id=get(ledger+i),size=get(ledger+i+40);
        uint64_t space=OLD_RECORD==56?get(ledger+i+48):0;
        if(!id || id>UINT16_MAX || !size || size>FILE_LIMIT ||
           (OLD_RECORD==56 && (!space || space>key_space(lane)))) return 0;
        for(size_t j=8;j<i;j+=RECORD)
            if(get(ledger+j)==id && (OLD_RECORD==48 || get(ledger+j+48)==space) &&
               equal(ledger+j+OLD_RECORD,ledger+i+OLD_RECORD,16)) return 0;
    }
    return 1;
}
int bf_probe(efs *fs,unsigned lanes,uint64_t *value) {
    *value=0;
    if(!lanes || lanes>LANES) return 0;
    for(unsigned lane=0;lane<lanes;lane++) {
        efs_info info;
        size_t n;
        if(efs_stat(fs,0,0,root[lane],&info) || info.kind!=EFS_DIR || !load(fs,lane,&n)) return 0;
        *value+=(n-8)/RECORD;
    }
    return 1;
}
static unsigned status(int rc) {
    return rc==EFS_MISSING?B_ABSENT:rc==EFS_LIMIT?B_LIMIT:
           rc==EFS_PATH_ERROR || rc==EFS_KIND?B_REFUSED:B_STORAGE;
}
static int full_path(unsigned lane,const char in[B_PATH],char out[EFS_PATH],size_t *n) {
    size_t end=length(in,B_PATH);
    if(!end || end+SCOPE_BYTES>=EFS_PATH || in[0]=='/') return 0;
    copy(out,root[lane],SCOPE_BYTES-1);
    out[SCOPE_BYTES-1]='/';
    copy(out+SCOPE_BYTES,in,end+1);
    *n=end+SCOPE_BYTES;
    return 1; /* efs_stat performs canonical validation of the resulting path */
}
static void fingerprint(bf_plan *p,const b_message *req) {
    /* Exact, domain-separated tuple. Fault mode, instance handle, and padding
       are not part of the durable request. */
    uint8_t encoded[8+8+EFS_PATH+B_DATA];
    copy(encoded,"APPEND1",8);
    put(encoded+8,p->path_size);
    copy(encoded+16,p->path,p->path_size);
    copy(encoded+16+p->path_size,req->data,(size_t)req->n);
    tw_hash(encoded,(unsigned)(16+p->path_size+req->n),p->fingerprint);
}
unsigned bf_prepare(efs *fs,unsigned lane,uint64_t epoch,const b_message *req,bf_plan *p,
                    const uint8_t lineage[16],uint64_t space,int current,int writable) {
    efs_info info;
    unsigned i=0;
    if(req->op==B_OPEN) {
        if(!full_path(lane,req->path,p->path,&p->path_size)) return B_REFUSED;
        int rc=efs_stat(fs,0,0,p->path,&info);
        if(rc && rc!=EFS_MISSING) return status(rc);
        if(!rc && info.kind!=EFS_FILE) return B_REFUSED;
        unsigned free_slot=HANDLES;
        for(i=0;i<HANDLES;i++) {
            if(handles[lane][i].epoch!=epoch) { if(free_slot==HANDLES) free_slot=i; }
            else if(length(handles[lane][i].path,EFS_PATH)==p->path_size &&
                    equal(handles[lane][i].path,p->path,p->path_size)) {
                p->slot=i; p->value=handles[lane][i].id; return B_OK;
            }
        }
        if(free_slot==HANDLES || issued==UINT16_MAX) return B_LIMIT;
        p->slot=free_slot; p->value=issued+1;
        return B_OK;
    }
    if(req->op!=B_QUERY) {
        while(i<HANDLES && (handles[lane][i].epoch!=epoch || handles[lane][i].id!=req->handle)) ++i;
        if(i==HANDLES) return req->op==B_ADD && !writable?B_RESYNC:B_STALE;
        p->slot=i;
        p->path_size=length(handles[lane][i].path,EFS_PATH);
        copy(p->path,handles[lane][i].path,p->path_size+1);
    }
    switch(req->op) {
    case B_CLOSE: return B_OK;
    case B_STAT: case B_READ: {
        int rc=efs_stat(fs,0,0,p->path,&info);
        if(rc) return status(rc);
        if(info.kind!=EFS_FILE) return B_REFUSED;
        p->value=info.size;
        if(req->op==B_READ) {
            rc=efs_read(fs,0,p->path,req->delta,p->data,sizeof(p->data),&p->n);
            if(rc) return status(rc);
            p->value=p->n;
        }
        return B_OK;
    }
    case B_QUERY: case B_ADD: break;
    default: return B_REFUSED;
    }
    if(!req->id || req->id>UINT16_MAX) return B_REFUSED;
    if(req->op==B_ADD) {
        if(!req->n || req->n>B_DATA || req->fault>B_AFTER) return B_REFUSED;
        fingerprint(p,req);
    }
    if(!load(fs,lane,&p->ledger_size)) return B_STORAGE;
    for(size_t at=8;at<p->ledger_size;at+=RECORD) if(get(ledger+at)==req->id && (OLD_RECORD==48 || get(ledger+at+48)==space) &&
       equal(ledger+at+OLD_RECORD,lineage,16)) {
        p->existing=1;
        if(req->op==B_ADD && !equal(ledger+at+8,p->fingerprint,32)) return writable?B_CONFLICT:B_RESYNC;
        p->value=get(ledger+at+40);
        return B_OK;
    }
    if(req->op==B_QUERY) return lc_receipt(LC_RECEIPT_ABSENT,current)==LC_UNKNOWN?B_RESYNC:B_ABSENT;
    if(!writable) return B_RESYNC;
    if(p->ledger_size>sizeof(ledger)-RECORD) return B_LIMIT;
    int rc=efs_stat(fs,0,0,p->path,&info);
    if(rc && rc!=EFS_MISSING) return status(rc);
    if(!rc && info.kind!=EFS_FILE) return B_REFUSED;
    p->value=rc?0:info.size;
    if(p->value>FILE_LIMIT-req->n) return B_LIMIT;
    p->proposal=p->value+req->n; p->mutation=1;
    return B_OK;
}
unsigned bf_stage(efs *fs,unsigned lane,const b_message *req,const bf_plan *p,
                  const uint8_t lineage[16],uint64_t space) {
    if(!efs_lineage_current(fs,lineage) || !p->mutation || p->ledger_size>sizeof(ledger)-RECORD) return B_REFUSED;
    put(ledger+p->ledger_size,req->id);
    copy(ledger+p->ledger_size+8,p->fingerprint,32);
    put(ledger+p->ledger_size+40,p->proposal);
    if(OLD_RECORD==56) put(ledger+p->ledger_size+48,space);
    copy(ledger+p->ledger_size+OLD_RECORD,lineage,16);
    /* Resident-only root transaction: the caller supplied neither this
       authority nor the private receipt path. p->path came from its handle. */
    int rc=efs_begin(fs,"/");
    if(rc) return status(rc);
    rc=efs_create(fs,p->path,EFS_FILE);
    if(rc==EFS_EXISTS) rc=EFS_OK;
    if(!rc) rc=efs_write(fs,p->path,p->value,req->data,(size_t)req->n);
    if(!rc) {
        rc=efs_create(fs,receipts[lane],EFS_FILE);
        if(rc==EFS_EXISTS) rc=EFS_OK;
    }
    if(!rc) rc=efs_replace(fs,receipts[lane],ledger,p->ledger_size+RECORD);
    if(rc) efs_discard(fs);
    return rc?status(rc):B_OK;
}
void bf_complete(unsigned lane,uint64_t epoch,const b_message *req,const bf_plan *p) {
    if(req->op==B_OPEN && handles[lane][p->slot].epoch!=epoch) {
        handles[lane][p->slot].epoch=epoch;
        handles[lane][p->slot].id=++issued;
        copy(handles[lane][p->slot].path,p->path,p->path_size+1);
    } else if(req->op==B_CLOSE) handles[lane][p->slot].epoch=0;
}
