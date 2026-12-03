#include "eid_object.h"
#include "../src/hash.h"
#ifdef EIDOLON_PKG_CODECS
#include "../guest/object_codec.h"
static uint8_t packed[OC_ENCODED_MAX];
static const uint8_t zero_tag[8]={'E','I','D','O','Z','E','R',0};
static const uint8_t lz4_tag[8]={'E','I','D','O','L','Z','4',0};
#endif

#define POOL "/obj/.pool"
static const char profile[]="EIDPOOL1\nchunker whole-v1\nhash sha256\n";
static const uint8_t tag[8]={'E','I','D','O','B','J','1',0};
_Static_assert(5+64+1<=EFS_PATH,"object index key is an EFS path");

static void copy(void *a,const void *b,size_t n) {
    volatile uint8_t *d=a; const uint8_t *s=b; while(n--) *d++=*s++;
}
static int same(const void *a,const void *b,size_t n) {
    const uint8_t *p=a,*q=b;
    while(n--) if(*p++!=*q++) return 0;
    return 1;
}
static void key(char out[EFS_PATH],const uint8_t hash[32]) {
    static const char hex[]="0123456789abcdef";
    copy(out,"/obj/",5);
    for(unsigned i=0;i<32;i++) {
        out[5+2*i]=hex[hash[i]>>4]; out[6+2*i]=hex[hash[i]&15];
    }
    out[69]=0;
}
int eo_pool(efs *fs,unsigned draft) {
    efs_info info;
    size_t got=0;
    uint8_t raw[sizeof(profile)-1];
    int rc=efs_stat(fs,draft,0,POOL,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size!=sizeof(raw)) return EFS_FORMAT;
    rc=efs_read(fs,draft,POOL,0,raw,sizeof(raw),&got);
    return rc?rc:got==sizeof(raw) && same(raw,profile,sizeof(raw))?EFS_OK:EFS_FORMAT;
}
int eo_pool_open_draft(efs *fs) {
    int rc=eo_pool(fs,1);
    if(rc!=EFS_MISSING) return rc;
    /* Never silently adopt a pre-existing unmarked object directory. */
    rc=efs_create(fs,"/obj",EFS_DIR);
    if(rc) return rc==EFS_EXISTS?EFS_FORMAT:rc;
    rc=efs_create(fs,POOL,EFS_FILE);
    return rc?rc:efs_replace(fs,POOL,profile,sizeof(profile)-1);
}
typedef struct {
    efs *fs;
    const char *path;
    unsigned draft;
    uint64_t serial;
} object_view;
static int read_exact(const object_view *v,uint64_t off,void *out,size_t n) {
    size_t got=0;
    int rc=v->serial?efs_lease_read(v->fs,v->serial,off,out,n,&got):
                     efs_read(v->fs,v->draft,v->path,off,out,n,&got);
    return rc?rc:got==n?EFS_OK:EFS_FORMAT;
}
enum { EO_RAW=3 };
static int describe(const object_view *v,const efs_info *info,size_t cap,
                    size_t *size,uint64_t *stored,unsigned *mode) {
    uint8_t head[EO_HEADER];
    if(info->kind!=EFS_FILE || info->size<EO_HEADER) return EFS_FORMAT;
    int rc=read_exact(v,0,head,sizeof(head));
    if(rc) return rc;
    uint64_t length=0;
    for(unsigned i=0;i<8;i++) length|=(uint64_t)head[8+i]<<(8*i);
    if(length>UINT32_MAX || length>cap) return EFS_FORMAT;
    *size=(size_t)length;
    *stored=info->size-EO_HEADER;
    if(same(head,tag,8)) {
        *mode=EO_RAW;
        return *stored==length?EFS_OK:EFS_FORMAT;
    }
#ifdef EIDOLON_PKG_CODECS
    *mode=same(head,zero_tag,8)?OC_ZERO:same(head,lz4_tag,8)?OC_LZ4:0;
    if(*mode && length<=OC_MAX && *stored<=sizeof(packed) &&
       (*mode==OC_ZERO?!*stored:!!*stored)) return EFS_OK;
#endif
    return EFS_FORMAT;
}
static int verify_payload(const object_view *v,size_t size,uint64_t stored,unsigned mode,
                          const uint8_t digest[32],uint8_t *raw) {
    int rc;
    if(mode==EO_RAW) rc=read_exact(v,EO_HEADER,raw,size);
#ifdef EIDOLON_PKG_CODECS
    else {
        rc=read_exact(v,EO_HEADER,packed,(size_t)stored);
        if(!rc) {
            rc=gu_codec(mode,packed,(size_t)stored,raw,size);
            if(rc) rc=rc==OC_TIMER?EFS_STOP:rc==OC_MEMORY?EFS_LIMIT:EFS_FORMAT;
        }
    }
#else
    else return EFS_FORMAT;
    (void)stored;
#endif
    if(rc) return rc;
    uint8_t hash[32];
    tw_hash(raw,(unsigned)size,hash);
    return same(hash,digest,32)?EFS_OK:EFS_FORMAT;
}
static int read_current(efs *fs,unsigned draft,const uint8_t digest[32],size_t *size,
                        size_t capacity,uint8_t *raw,unsigned *mode,int infer) {
    char path[EFS_PATH];
    efs_info info;
    key(path,digest);
    const object_view v={fs,path,draft,0};
    int rc=efs_stat(fs,draft,0,path,&info);
    uint64_t stored=0;
    size_t declared=0;
    if(!rc) rc=describe(&v,&info,capacity,&declared,&stored,mode);
    if(!rc && !infer && *size!=declared) rc=EFS_FORMAT;
    if(!rc) rc=verify_payload(&v,declared,stored,*mode,digest,raw);
    if(!rc) *size=declared;
    return rc;
}
int eo_read(efs *fs,unsigned draft,const uint8_t digest[32],size_t expected,uint8_t *raw,size_t cap) {
    if(expected>UINT32_MAX || expected>cap) return EFS_LIMIT;
    unsigned mode=0;
    return read_current(fs,draft,digest,&expected,cap,raw,&mode,0);
}
#ifdef EIDOLON_PKG_RECODE
static uint8_t candidate[EO_HEADER+OC_ENCODED_MAX];
const char *eo_mode_name(unsigned mode) {
    return mode==EO_RAW?"raw":mode==OC_ZERO?"zero":mode==OC_LZ4?"lz4":"unknown";
}
int eo_hold_open(efs *fs,const uint8_t digest[32],eo_hold *out) {
    if(out->serial) return EFS_STATE;
    int rc=eo_pool(fs,0);
    if(rc) return rc;
    char path[EFS_PATH];
    key(path,digest);
    efs_info info;
    uint64_t serial=0;
    rc=efs_lease_open(fs,path,&serial,&info);
    if(rc) return rc;
    const object_view v={fs,0,0,serial};
    rc=describe(&v,&info,OC_MAX,&out->size,&out->stored,&out->mode);
    if(rc) { efs_lease_close(fs,serial); return rc; }
    copy(out->digest,digest,32);
    out->serial=serial;
    return EFS_OK;
}
int eo_hold_drop(efs *fs,eo_hold *hold) {
    if(!hold->serial) return EFS_STALE;
    int rc=efs_lease_close(fs,hold->serial);
    hold->serial=0;
    return rc;
}
int eo_hold_finish(efs *fs,eo_hold *hold,uint8_t *raw,size_t cap) {
    if(!hold->serial) return EFS_STALE;
    const object_view v={fs,0,0,hold->serial};
    int rc=hold->size>cap?EFS_LIMIT:
        verify_payload(&v,hold->size,hold->stored,hold->mode,hold->digest,raw);
    int closed=eo_hold_drop(fs,hold);
    return rc?rc:closed;
}
int eo_verify(efs *fs,const uint8_t digest[32],uint8_t *raw,size_t cap,unsigned *mode) {
    int rc=eo_pool(fs,0);
    size_t size=0;
    return rc?rc:read_current(fs,0,digest,&size,cap,raw,mode,1);
}
int eo_recode(efs *fs,const uint8_t digest[32],const char *source,uint8_t *raw,size_t cap,
              efs_prepublished hook) {
    if(fs->editing) return EFS_STATE;
    int rc=eo_pool(fs,0);
    size_t decoded=0;
    unsigned mode;
    if(!rc) rc=read_current(fs,0,digest,&decoded,cap,raw,&mode,1);
    if(rc) return rc;
    efs_info info;
    rc=efs_stat(fs,0,0,source,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size<EO_HEADER || info.size>sizeof(candidate)) return EFS_FORMAT;
    const object_view v={fs,source,0,0};
    rc=read_exact(&v,0,candidate,(size_t)info.size);
    if(rc) return rc;
    char path[EFS_PATH];
    key(path,digest);
    rc=efs_begin(fs,"/obj");
    if(rc) return rc;
    /* efs_replace stages only RAM pages; no NVMe write before verification. */
    rc=efs_replace(fs,path,candidate,(size_t)info.size);
    if(!rc) rc=eo_read(fs,1,digest,decoded,raw,cap);
    if(!rc) rc=efs_commit(fs,hook,0);
    if(rc) efs_discard(fs);
    return rc;
}
#endif
int eo_put(efs *fs,const uint8_t digest[32],const uint8_t *source,size_t n,uint8_t *scratch,size_t cap) {
    if(n>UINT32_MAX || n>cap) return EFS_LIMIT;
    char path[EFS_PATH]; key(path,digest);
    efs_info info;
    int rc=efs_stat(fs,1,0,path,&info);
    if(rc==EFS_MISSING) {
        uint8_t head[EO_HEADER]; copy(head,tag,8);
        size_t stored=n;
#ifdef EIDOLON_PKG_CODECS
        if(n) {
            size_t i=0;
            while(i<n && !source[i]) ++i;
            if(i==n) { copy(head,zero_tag,8); stored=0; }
        }
#endif
        uint64_t length=n;
        for(unsigned i=0;i<8;i++) head[8+i]=(uint8_t)(length>>(8*i));
        rc=efs_create(fs,path,EFS_FILE);
        if(!rc) rc=efs_write(fs,path,0,head,sizeof(head));
        if(!rc && stored) rc=efs_write(fs,path,EO_HEADER,source,stored);
    }
    if(rc) return rc;
    rc=eo_read(fs,1,digest,n,scratch,cap);
    return rc?rc:same(scratch,source,n)?EFS_OK:EFS_FORMAT;
}
