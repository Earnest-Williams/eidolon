#include "efs.h"
#include "hash.h"

#define LIMIT_SIZE ((uint64_t)UINT32_MAX * EFS_BLOCK)
/* Root header (EFSROOT3). Optional fields are zero when their flag is clear. */
enum { HDR=32, CRC_AT=EFS_BLOCK-4,
       R_NEXT=32, R_ROOT_OID=40, R_PUBLISHED=56, R_LINEAGE=64, R_LINEAGE_SINCE=80,
       R_HISTORY=88, R_ACTOR=96, R_NAME=100, R_NAME_END=R_NAME+EFS_HISTORY_NAME+1,
       R_COUNTS=128, R_PTRS=144, R_PTR_MAX=(CRC_AT-R_PTRS)/16,
       ROOT_TIMES=0x100, ROOT_LINEAGE=0x200, ROOT_HISTORY=0x400,
       /* Records. A binding is the path, its object and its parent; an
          object its locator, identity, size, kind, extent count and times;
          a run its object, first page, page count and first block. */
       BIND_RECORD=EFS_PATH+16, OBJECT_RECORD=64, RUN_RECORD=24, PTR_RECORD=16 };
_Static_assert(HDR+EFS_BIND_PER_LEAF*BIND_RECORD<=CRC_AT,"bindings fit a leaf");
_Static_assert(HDR+EFS_OBJECT_PER_LEAF*OBJECT_RECORD<=CRC_AT,"objects fit a leaf");
_Static_assert(HDR+EFS_RUN_PER_LEAF*RUN_RECORD<=CRC_AT,"runs fit a leaf");
_Static_assert(HDR+EFS_PTR_PER_INDEX*PTR_RECORD<=CRC_AT,"pointers fit an index block");
_Static_assert(EFS_TREES*EFS_INDEX_MAX<=R_PTR_MAX,"index pointers fit the root");
_Static_assert(R_NAME_END<=R_COUNTS,"history fits the root");
static const char *const leaf_magic[EFS_TREES]={"EFSBIND3","EFSOBJS3","EFSRUNS3"};
static const unsigned per_leaf[EFS_TREES]={EFS_BIND_PER_LEAF,EFS_OBJECT_PER_LEAF,EFS_RUN_PER_LEAF};
static const unsigned record_size[EFS_TREES]={BIND_RECORD,OBJECT_RECORD,RUN_RECORD};
static const unsigned leaf_base[EFS_TREES]={0,EFS_BIND_LEAVES,EFS_BIND_LEAVES+EFS_OBJECT_LEAVES};
static const unsigned leaf_room[EFS_TREES]={EFS_BIND_LEAVES,EFS_OBJECT_LEAVES,EFS_RUN_LEAVES};

static void move(void *to,const void *from,size_t n) {
    uint8_t *d=to; const uint8_t *s=from;
    while(n--) *d++=*s++;
}
static void zero(void *to,size_t n) {
    uint8_t *d=to; while(n--) *d++=0;
}
static efs_rc diagnostic(efs *f,efs_rc rc,enum efs_reason why,uint64_t need,uint64_t can) {
    f->diag=(efs_diag){why,need,can,f->editing && f->overlay.gen!=UINT64_MAX?f->overlay.gen+1:0,f->editing,0};
    return rc;
}
static int allzero(const void *p,size_t n) {
    const uint8_t *s=p;
    while(n--) if (*s++) return 0;
    return 1;
}
static int same(const void *p,const void *q,size_t n) {
    const uint8_t *a=p,*b=q;
    while(n--) if (*a++!=*b++) return 0;
    return 1;
}
static uint64_t get(const uint8_t *p,unsigned n) {
    uint64_t x=0;
    for(unsigned i=0;i<n;i++) x|=(uint64_t)p[i]<<(8*i);
    return x;
}
static void put(uint8_t *p,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(x>>(8*i));
}
uint32_t efs_crc(const void *p,size_t n) {
    const uint8_t *s=p; uint32_t c=UINT32_MAX;
    while(n--) {
        c^=*s++;
        for(unsigned i=0;i<8;i++) c=(c>>1)^((0u-(c&1u))&0x82f63b78u);
    }
    return ~c;
}
static int checked(const uint8_t *p,const char *magic) {
    return same(p,magic,8) && get(p+CRC_AT,4)==efs_crc(p,CRC_AT);
}
int efs_media_uuid(const uint8_t *b,const uint8_t id[16]) {
    return checked(b,"EIDFS003") && get(b+8,4)==3 && same(b+64,id,16);
}
static void seal(uint8_t *p) { put(p+CRC_AT,4,efs_crc(p,CRC_AT)); }
static unsigned pathlen(const char *s) {
    if (!s || s[0]!='/') return 0;
    for(unsigned i=1,start=1;i<EFS_PATH;i++) {
        unsigned c=(unsigned char)s[i];
        if (!c && i==1) return i;
        if (c=='/' || !c) {
            unsigned n=i-start;
            if (!n || (s[start]=='.' && (n==1 || (n==2 && s[start+1]=='.')))) return 0;
            if (!c) return i;
            start=i+1;
        } else if (c<33 || c>126 || c=='\\') return 0;
    }
    return 0;
}
static int order(const char *a,const char *b) {
    for(unsigned i=0;i<EFS_PATH;i++) {
        unsigned x=(unsigned char)a[i],y=(unsigned char)b[i];
        if(x!=y) return x<y?-1:1;
        if(!x) return 0;
    }
    return 0;
}
static int within(const char *root,const char *p) {
    if(root[0] && !root[1]) return 1;
    unsigned i=0;
    while(root[i] && root[i]==p[i]) ++i;
    return !root[i] && (!p[i] || p[i]=='/');
}
static unsigned seek(const efs_root *r,const char *path) {
    unsigned lo=0,hi=r->n;
    while(lo<hi) {
        unsigned m=lo+(hi-lo)/2;
        if(order(r->bindings[m].path,path)<0) lo=m+1; else hi=m;
    }
    return lo;
}
/* Objects are kept sorted by locator. */
static unsigned object_slot(const efs_root *r,uint64_t id) {
    unsigned lo=0,hi=r->nobj;
    while(lo<hi) {
        unsigned m=lo+(hi-lo)/2;
        if(r->objects[m].id<id) lo=m+1; else hi=m;
    }
    return lo<r->nobj && r->objects[lo].id==id?lo:EFS_ENTRIES;
}
static unsigned leaf_offset(const char *path,unsigned len) {
    while(path[len-1]!='/') --len;
    return len;
}
/* Bindings are sorted by path, and a binding's path is its parent's path
   and its name, so a name resolves by search. */
static uint64_t binding_lookup(const efs_root *r,const char *path) {
    if(!path[1]) return 1;
    unsigned at=seek(r,path);
    return at<r->n && !order(r->bindings[at].path,path)?r->bindings[at].object:0;
}
static const efs_object *lookup(const efs_root *r,const char *path) {
    unsigned i=object_slot(r,binding_lookup(r,path));
    return i==EFS_ENTRIES?0:&r->objects[i];
}
static uint64_t binding_parent(const efs_root *r,const char *path,unsigned start) {
    if(start==1) return 1;
    char prefix[EFS_PATH];
    move(prefix,path,start-1); prefix[start-1]=0;
    const efs_object *d=lookup(r,prefix);
    return d && d->kind==EFS_DIR?d->id:0;
}
static void fill_binding(efs_binding *b,const char *path,unsigned len,uint64_t parent,uint64_t object) {
    zero(b,sizeof(*b)); move(b->path,path,len);
    b->parent=parent; b->object=object;
}
static void insert_binding(efs_root *r,unsigned at,const char *path,unsigned len,
                           uint64_t parent,uint64_t object) {
    /* The caller may have supplied a path into a binding being moved. */
    efs_binding binding;
    fill_binding(&binding,path,len,parent,object);
    for(unsigned i=r->n;i>at;i--) move(&r->bindings[i],&r->bindings[i-1],sizeof(efs_binding));
    move(&r->bindings[at],&binding,sizeof(binding));
    ++r->n;
}
/* Copy a root in proportion to what it holds. */
static void copy_root(efs_root *to,const efs_root *from) {
    if(to==from) return;
    move(to,from,__builtin_offsetof(efs_root,bindings));
    move(to->bindings,from->bindings,from->n*sizeof(efs_binding));
    move(to->objects,from->objects,from->nobj*sizeof(efs_object));
    move(to->runs,from->runs,from->nrun*sizeof(efs_run));
}
static uint64_t root_block(unsigned slot) { return 1+slot; }
static uint64_t super_block(const efs *f,unsigned slot) { return slot?f->dev.blocks-1:0; }
static uint64_t page_count(uint64_t size) { return (size+EFS_BLOCK-1)/EFS_BLOCK; }
static uint64_t mapped(const efs_root *,const efs_object *,uint32_t);
static void chain(efs *f,const uint8_t *block,uint8_t *digest) {
    if(digest) {
        move(f->chain,digest,32); move(f->chain+32,block,EFS_BLOCK);
        tw_hash(f->chain,sizeof(f->chain),digest);
    }
}
static int oid_cmp(const efs_oid *a,const efs_oid *b) {
    for(unsigned i=0;i<16;i++) if(a->bytes[i]!=b->bytes[i]) return a->bytes[i]<b->bytes[i]?-1:1;
    return 0;
}
/* Heap sort: bounded stack, no allocation. */
static void sift_oids(efs_oid *v,size_t at,size_t n) {
    for(;;) {
        size_t child=2*at+1;
        if(child>=n) return;
        if(child+1<n && oid_cmp(&v[child],&v[child+1])<0) ++child;
        if(oid_cmp(&v[at],&v[child])>=0) return;
        efs_oid t=v[at]; v[at]=v[child]; v[child]=t; at=child;
    }
}
static void sort_oids(efs_oid *v,size_t n) {
    for(size_t i=n/2;i--;) sift_oids(v,i,n);
    for(size_t i=n;i-->1;) {
        efs_oid t=v[0]; v[0]=v[i]; v[i]=t; sift_oids(v,0,i);
    }
}
static void sift_objects(efs_object *v,size_t at,size_t n) {
    for(;;) {
        size_t child=2*at+1;
        if(child>=n) return;
        if(child+1<n && v[child].id<v[child+1].id) ++child;
        if(v[at].id>=v[child].id) return;
        efs_object t; move(&t,&v[at],sizeof(t)); move(&v[at],&v[child],sizeof(t)); move(&v[child],&t,sizeof(t)); at=child;
    }
}
static void sort_objects(efs_object *v,size_t n) {
    for(size_t i=n/2;i--;) sift_objects(v,i,n);
    for(size_t i=n;i-->1;) {
        efs_object t; move(&t,&v[0],sizeof(t)); move(&v[0],&v[i],sizeof(t)); move(&v[i],&t,sizeof(t)); sift_objects(v,0,i);
    }
}
/* Check canonical objects only. All aliases share the same in-memory record. */
static int oid_used(const efs_root *r,const efs_oid *id,unsigned n) {
    if(same(r->root_oid.bytes,id->bytes,sizeof(id->bytes))) return 1;
    for(unsigned i=0;i<n;i++)
        if(same(r->objects[i].oid.bytes,id->bytes,sizeof(id->bytes))) return 1;
    return 0;
}
/* Mark blocks in a bitmap. Return 0, marking nothing, when one is already set. */
static int claim(uint64_t *map,uint64_t start,uint64_t count) {
    for(uint64_t b=start;b<start+count;b++) if(map[b/64]>>(b%64)&1) return 0;
    for(uint64_t b=start;b<start+count;) {
        if(!(b%64) && start+count-b>=64) { map[b/64]=UINT64_MAX; b+=64; continue; }
        map[b/64]|=UINT64_C(1)<<(b%64); ++b;
    }
    return 1;
}
static void mark(uint64_t *map,uint64_t start,uint64_t count) {
    for(uint64_t b=start;b<start+count;) {
        if(!(b%64) && start+count-b>=64) { map[b/64]=UINT64_MAX; b+=64; continue; }
        map[b/64]|=UINT64_C(1)<<(b%64); ++b;
    }
}
static int marked(const uint64_t *map,uint64_t b) { return (map[b/64]>>(b%64))&1; }
static void clear_map(uint64_t *map,uint64_t blocks) {
    zero(map,(size_t)((blocks+63)/64)*sizeof(uint64_t));
}
static unsigned namespace_mode(uint64_t incompat) {
    if(incompat&EFS_FEATURE_RANDOM_IDS) return EFS_NS_RANDOM128;
    return (incompat&EFS_FEATURE_NAMESPACE)?EFS_NS_SEQUENTIAL:EFS_NS_NONE;
}
/* Locators are monotonic within one history, even between non-adjacent
 * retained generations. IDs are only comparable after random activation. */
static int namespace_sequence(const efs_root *old,const efs_root *newer) {
    if(newer->namespace_mode<old->namespace_mode ||
       (old->namespace_mode && newer->next_object<old->next_object)) return 0;
    if(old->namespace_mode!=EFS_NS_RANDOM128) return 1;
    if(!same(old->root_oid.bytes,newer->root_oid.bytes,16)) return 0;
    for(unsigned i=0;i<newer->nobj;i++) {
        const efs_object *o=&newer->objects[i];
        unsigned j=object_slot(old,o->id);
        if(j==EFS_ENTRIES) {
            if(o->id<old->next_object || oid_used(old,&o->oid,old->nobj)) return 0;
        } else if(o->kind!=old->objects[j].kind ||
                  !same(old->objects[j].oid.bytes,o->oid.bytes,16)) return 0;
    }
    return 1;
}
/* Pin banks relocate their index pointers. Compare decoded trees rather
 * than wire digests when the same generation is present in two places. */
static int history_name(const char *p) {
    unsigned n=0;
    for(;n<=EFS_HISTORY_NAME && p[n];n++) {
        const unsigned c=(unsigned char)p[n];
        if(!((c>='a' && c<='z') || (c>='0' && c<='9') || (c=='-' && n))) return 0;
    }
    return n && n<=EFS_HISTORY_NAME && p[n-1]!='-' && allzero(p+n,EFS_HISTORY_NAME+1-n);
}
static int same_generation(const efs_root *a,const efs_root *b) {
    if(a->namespace_mode!=b->namespace_mode || a->next_object!=b->next_object ||
       a->times!=b->times || a->published!=b->published ||
       a->history.actor!=b->history.actor || a->history.predecessor!=b->history.predecessor ||
       !same(a->history.name,b->history.name,sizeof(a->history.name)) ||
       a->lineage_since!=b->lineage_since || !same(a->lineage,b->lineage,16) ||
       !same(a->root_oid.bytes,b->root_oid.bytes,16) ||
       a->n!=b->n || a->nobj!=b->nobj || a->nrun!=b->nrun) return 0;
    for(unsigned i=0;i<a->n;i++) {
        const efs_binding *x=&a->bindings[i],*y=&b->bindings[i];
        if(order(x->path,y->path) || x->object!=y->object || x->parent!=y->parent) return 0;
    }
    for(unsigned i=0;i<a->nobj;i++) {
        const efs_object *x=&a->objects[i],*y=&b->objects[i];
        if(x->id!=y->id || x->kind!=y->kind || x->size!=y->size ||
           x->first!=y->first || x->nr!=y->nr || !same(x->oid.bytes,y->oid.bytes,16) ||
           x->created!=y->created || x->modified!=y->modified) return 0;
    }
    for(unsigned i=0;i<a->nrun;i++) {
        const efs_run *x=&a->runs[i],*y=&b->runs[i];
        if(x->logical!=y->logical || x->count!=y->count || x->physical!=y->physical) return 0;
    }
    return 1;
}
static int namespace_agrees(const efs_root *a,const efs_root *b) {
    /* A pin can shadow an explicit generation read even in legacy mode. */
    if(a->gen==b->gen) return same_generation(a,b);
    if(a->namespace_mode!=EFS_NS_RANDOM128 && b->namespace_mode!=EFS_NS_RANDOM128) return 1;
    return a->gen<b->gen ? namespace_sequence(a,b) : namespace_sequence(b,a);
}
static void decode_ptr(efs_ptr *p,const uint8_t *at) {
    p->block=get(at,8); p->crc=(uint32_t)get(at+8,4); p->count=(uint32_t)get(at+12,4);
}
static void encode_ptr(uint8_t *at,const efs_ptr *p) {
    put(at,8,p->block); put(at+8,4,p->crc); put(at+12,4,p->count);
}
/* Read one index or leaf block named by a pointer. Its checksum must match
   the pointer's, so a stale copy of a valid block cannot stand in for it. */
static efs_rc child_block(efs *f,const efs_ptr *p,const char *magic,unsigned tree,uint64_t gen,
                          uint64_t last,uint8_t *b,uint8_t *digest,unsigned leaf) {
    if(p->block<EFS_FIRST_DATA || p->block>=last || !claim(f->seen,p->block,1)) return EFS_FORMAT;
    if(!f->dev.read(f->dev.ctx,p->block,b)) return EFS_IO;
    const uint64_t written=get(b+8,8);
    if(!checked(b,magic) || get(b+CRC_AT,4)!=p->crc || !written || written>gen ||
       (leaf && get(b+16,4)!=p->count) || get(b+20,4)!=tree || !allzero(b+24,8)) return EFS_FORMAT;
    chain(f,b,digest);
    return EFS_OK;
}
static int decode_binding(efs_root *r,const uint8_t *row) {
    const char *path=(const char *)row;
    const unsigned len=pathlen(path);
    if(len<=1 || !allzero(row+len,EFS_PATH-len) ||
       (r->n && order(r->bindings[r->n-1].path,path)>=0)) return 0;
    efs_binding *b=&r->bindings[r->n++];
    fill_binding(b,path,len,get(row+EFS_PATH+8,8),get(row+EFS_PATH,8));
    return 1;
}
static int decode_object(efs_root *r,const uint8_t *row) {
    efs_object *a=&r->objects[r->nobj];
    zero(a,sizeof(*a));
    a->id=get(row,8); move(a->oid.bytes,row+8,16); a->size=get(row+24,8);
    a->kind=(uint32_t)get(row+32,4); a->nr=(uint32_t)get(row+36,4);
    a->created=get(row+40,8); a->modified=get(row+48,8);
    const int random=r->namespace_mode==EFS_NS_RANDOM128;
    if(a->id<2 || a->id>=r->next_object || (r->nobj && r->objects[r->nobj-1].id>=a->id) ||
       a->size>LIMIT_SIZE || !allzero(row+56,8) ||
       (random?allzero(a->oid.bytes,16):!allzero(a->oid.bytes,16)) ||
       (!r->times && (a->created || a->modified)) ||
       !(a->kind==EFS_FILE || (a->kind==EFS_DIR && !a->size && !a->nr))) return 0;
    ++r->nobj;
    return 1;
}
/* Runs arrive sorted by object, then page; owner walks the objects. */
static int decode_run(efs_root *r,const uint8_t *row,unsigned *owner,unsigned *left,uint64_t *end,
                      efs *f,uint64_t last) {
    efs_run *x=&r->runs[r->nrun];
    const uint64_t object=get(row,8);
    x->logical=(uint32_t)get(row+8,4); x->count=(uint32_t)get(row+12,4); x->physical=get(row+16,8);
    while(!*left && *owner<r->nobj) {
        r->objects[*owner].first=r->nrun;
        *left=r->objects[(*owner)++].nr;
        *end=0;
    }
    if(!*left) return 0;
    const efs_object *a=&r->objects[*owner-1];
    if(object!=a->id || !x->count || x->logical<*end ||
       (uint64_t)x->logical+x->count>page_count(a->size) ||
       x->physical<EFS_FIRST_DATA || x->physical>=last || x->count>last-x->physical ||
       !claim(f->seen,x->physical,x->count)) return 0;
    *end=(uint64_t)x->logical+x->count;
    --*left; ++r->nrun;
    return 1;
}
static efs_rc load_records(efs *,efs_root *,uint64_t,uint64_t,uint8_t *,const unsigned [EFS_TREES],int);
static efs_rc load_tree(efs *f,efs_root *r,uint64_t gen,uint64_t base,uint64_t last,uint8_t *digest) {
    uint8_t *b=f->buf;
    r->gen=0; r->n=r->nobj=r->nrun=0;
    zero(&r->layout,sizeof(r->layout.nleaf)+sizeof(r->layout.nindex));
    zero(r->lineage,sizeof(r->lineage)); r->lineage_since=0;
    if(digest) zero(digest,32);
    if(!f->dev.read(f->dev.ctx,base,b)) return EFS_IO;
    /* The low byte is the namespace mode; high bits mark optional fields. */
    const unsigned word=(unsigned)get(b+28,4);
    if(!checked(b,"EFSROOT3") || get(b+8,8)!=gen || (word&~(ROOT_TIMES|ROOT_LINEAGE|ROOT_HISTORY|0xffu)) ||
       (word&0xffu)>EFS_NS_RANDOM128) return EFS_FORMAT;
    const unsigned entries=(unsigned)get(b+16,4), objects=(unsigned)get(b+20,4), nr=(unsigned)get(b+24,4);
    r->namespace_mode=word&0xffu;
    r->times=(word&ROOT_TIMES)!=0;
    const unsigned random=r->namespace_mode==EFS_NS_RANDOM128;
    r->next_object=get(b+R_NEXT,8);
    zero(&r->root_oid,sizeof(r->root_oid));
    if(random) {
        move(r->root_oid.bytes,b+R_ROOT_OID,sizeof(r->root_oid.bytes));
        if(allzero(r->root_oid.bytes,sizeof(r->root_oid.bytes))) return EFS_FORMAT;
    } else if(!allzero(b+R_ROOT_OID,16)) return EFS_FORMAT;
    r->published=r->times?get(b+R_PUBLISHED,8):0;
    if(!r->times && !allzero(b+R_PUBLISHED,8)) return EFS_FORMAT;
    r->incompat&=~(uint64_t)EFS_FEATURE_LINEAGE;
    const uint64_t lineage_since=get(b+R_LINEAGE_SINCE,8);
    if(word&ROOT_LINEAGE) {
        if(allzero(b+R_LINEAGE,sizeof(r->lineage)) || !lineage_since || lineage_since>gen) return EFS_FORMAT;
        r->incompat|=EFS_FEATURE_LINEAGE;
    } else if(!allzero(b+R_LINEAGE,24)) return EFS_FORMAT;
    zero(&r->history,sizeof(r->history));
    r->incompat&=~(uint64_t)EFS_FEATURE_HISTORY;
    if(word&ROOT_HISTORY) {
        const uint64_t predecessor=get(b+R_HISTORY,8);
        const unsigned actor=(unsigned)get(b+R_ACTOR,4);
        const char *name=(const char *)(b+R_NAME);
        if(!random || !predecessor || predecessor>=gen ||
           actor<EFS_HISTORY_CONTROLLER || actor>EFS_HISTORY_UNDO ||
           (actor==EFS_HISTORY_RESIDENT?!history_name(name):!allzero(name,EFS_HISTORY_NAME+1)))
            return EFS_FORMAT;
        r->history.predecessor=predecessor;
        r->history.actor=actor;
        move(r->history.name,name,sizeof(r->history.name));
        r->incompat|=EFS_FEATURE_HISTORY;
    } else if(!allzero(b+R_HISTORY,R_NAME_END-R_HISTORY)) return EFS_FORMAT;
    unsigned pointers=0;
    for(unsigned t=0;t<EFS_TREES;t++) {
        r->layout.nindex[t]=(unsigned)get(b+R_COUNTS+4*t,4);
        if(r->layout.nindex[t]>EFS_INDEX_MAX) return EFS_FORMAT;
        pointers+=r->layout.nindex[t];
    }
    if(r->next_object<2 || entries>EFS_ENTRIES || objects>entries || nr>EFS_EXTENTS ||
       !allzero(b+R_NAME_END,R_COUNTS-R_NAME_END) || !allzero(b+R_COUNTS+12,R_PTRS-R_COUNTS-12) ||
       !allzero(b+R_PTRS+16*pointers,CRC_AT-R_PTRS-16*pointers)) return EFS_FORMAT;
    /* This checked header can still rule out reusing its lineage even
       when a descendant is invalid and the tree cannot mount. */
    if(word&ROOT_LINEAGE) {
        move(r->lineage,b+R_LINEAGE,sizeof(r->lineage));
        r->lineage_since=lineage_since;
    }
    chain(f,b,digest);
    for(unsigned t=0,at=0;t<EFS_TREES;t++)
        for(unsigned i=0;i<r->layout.nindex[t];i++,at++) decode_ptr(&r->layout.index[t][i],b+R_PTRS+16*at);
    const unsigned expect[EFS_TREES]={entries,objects,nr};
    return load_records(f,r,gen,last,digest,expect,1);
}
/* Read a root's trees from its index pointers. tails: check that each
   file's last page is zero past its size (done once, when first loaded). */
static efs_rc load_records(efs *f,efs_root *r,uint64_t gen,uint64_t last,uint8_t *digest,
                           const unsigned expect[EFS_TREES],int tails) {
    uint8_t *leaf=f->leaf,*index=f->other;
    const unsigned random=r->namespace_mode==EFS_NS_RANDOM128;
    r->gen=0; r->n=r->nobj=r->nrun=0;
    zero(r->layout.nleaf,sizeof(r->layout.nleaf));
    clear_map(f->seen,last);
    unsigned owner=0,left=0;
    uint64_t end=0;
    for(unsigned t=0;t<EFS_TREES;t++) {
        unsigned got=0;
        if(!r->layout.nindex[t]!=!expect[t] || r->layout.nindex[t]>EFS_INDEX_MAX) return EFS_FORMAT;
        for(unsigned i=0;i<r->layout.nindex[t];i++) {
            efs_ptr *ip=&r->layout.index[t][i];
            if(!ip->count) return EFS_FORMAT;
            efs_rc rc=child_block(f,ip,"EFSINDX3",t,gen,last,index,digest,0);
            if(rc) return rc;
            /* An index block's count field holds its child pointers; the
               pointer to it holds the records beneath. */
            unsigned sum=0;
            const unsigned nkids=(unsigned)get(index+16,4);
            if(!nkids || nkids>EFS_PTR_PER_INDEX || !allzero(index+HDR+PTR_RECORD*nkids,CRC_AT-HDR-PTR_RECORD*nkids))
                return EFS_FORMAT;
            for(unsigned j=0;j<nkids;j++) {
                if(r->layout.nleaf[t]==leaf_room[t]) return EFS_FORMAT;
                efs_ptr *lp=&r->layout.leaf[leaf_base[t]+r->layout.nleaf[t]++];
                decode_ptr(lp,index+HDR+PTR_RECORD*j);
                if(!lp->count || lp->count>per_leaf[t] || lp->count>expect[t]-got) return EFS_FORMAT;
                rc=child_block(f,lp,leaf_magic[t],t,gen,last,leaf,digest,1);
                if(rc) return rc;
                const unsigned size=record_size[t];
                if(!allzero(leaf+HDR+size*lp->count,CRC_AT-HDR-size*lp->count)) return EFS_FORMAT;
                for(unsigned k=0;k<lp->count;k++) {
                    const uint8_t *row=leaf+HDR+size*k;
                    const int ok=t==0?decode_binding(r,row):t==1?decode_object(r,row):
                        decode_run(r,row,&owner,&left,&end,f,last);
                    if(!ok) return EFS_FORMAT;
                }
                got+=lp->count; sum+=lp->count;
            }
            if(sum!=ip->count) return EFS_FORMAT;
        }
        if(got!=expect[t]) return EFS_FORMAT;
    }
    /* Every object's runs were present and every object came with them. */
    while(!left && owner<r->nobj && !r->objects[owner].nr) r->objects[owner++].first=r->nrun;
    if(left || owner!=r->nobj) return EFS_FORMAT;
    if(random) {
        unsigned k=0;
        f->oids[k++]=r->root_oid;
        for(unsigned i=0;i<r->nobj;i++) f->oids[k++]=r->objects[i].oid;
        sort_oids(f->oids,k);
        for(unsigned i=1;i<k;i++) if(!oid_cmp(&f->oids[i-1],&f->oids[i])) return EFS_FORMAT;
    }
    /* Each binding names a live object under a live directory. Only files
       may have several names, all in one directory. Every object is named. */
    for(unsigned i=0;i<r->nobj;i++) f->scratch[i]=0;
    for(unsigned i=0;i<r->n;i++) {
        const efs_binding *x=&r->bindings[i];
        const unsigned slot=object_slot(r,x->object);
        const unsigned len=pathlen(x->path);
        if(slot==EFS_ENTRIES || x->parent!=binding_parent(r,x->path,leaf_offset(x->path,len)) || !x->parent)
            return EFS_FORMAT;
        if(f->scratch[slot] && (r->objects[slot].kind!=EFS_FILE || f->scratch[slot]!=x->parent))
            return EFS_FORMAT;
        f->scratch[slot]=x->parent;
    }
    for(unsigned i=0;i<r->nobj;i++) if(!f->scratch[i]) return EFS_FORMAT;
    for(unsigned i=0;i<r->nobj && tails;i++) {
        const efs_object *a=&r->objects[i];
        unsigned tail=(unsigned)(a->size%EFS_BLOCK);
        if(tail) {
            uint64_t block=mapped(r,a,(uint32_t)(a->size/EFS_BLOCK));
            if(block && !f->dev.read(f->dev.ctx,block,leaf)) return EFS_IO;
            if(block && !allzero(leaf+tail,EFS_BLOCK-tail)) return EFS_FORMAT;
        }
    }
    r->gen=gen; return EFS_OK;
}
/* A superblock can still prove publication order if its tree is damaged. */
typedef struct { uint64_t gen; unsigned namespace_hint, crash_hint, lineage_marked; } efs_super;
/* EFS_IO is deliberately distinct: an unreadable bank may own pages. */
static efs_rc load(efs *f,unsigned slot,efs_root *r,efs_super *super) {
    r->gen=0; r->n=r->nobj=r->nrun=0;
    zero(r->lineage,sizeof(r->lineage)); r->lineage_since=0;
    uint8_t *b=f->buf;
    uint64_t base=root_block(slot),last=f->dev.blocks-1;
    if(!f->dev.read(f->dev.ctx,super_block(f,slot),b)) return EFS_IO;
    if(same(b,"EIDFS",5) && get(b+CRC_AT,4)==efs_crc(b,CRC_AT) &&
       (!same(b,"EIDFS003",8) || get(b+8,4)!=3)) return EFS_UNSUPPORTED;
    if(!same(b,"EIDFS003",8) || get(b+8,4)!=3 || get(b+12,4)!=EFS_BLOCK ||
       get(b+16,8)!=f->dev.blocks || !get(b+24,8) || get(b+32,8)!=base ||
       allzero(b+64,16)) return EFS_FORMAT;
    r->incompat=get(b+56,8);
    super->namespace_hint=!!(r->incompat&EFS_FEATURE_NAMESPACE);
    super->crash_hint=!!(r->incompat&EFS_FEATURE_CRASH);
    if(!checked(b,"EIDFS003") || !allzero(b+80,CRC_AT-80)) return EFS_FORMAT;
    super->gen=get(b+24,8);
    super->lineage_marked=!!(r->incompat&EFS_FEATURE_LINEAGE);
    move(r->id,b+64,16);
    if((r->incompat & ~(uint64_t)(EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE|EFS_FEATURE_NAMESPACE|EFS_FEATURE_RANDOM_IDS|EFS_FEATURE_TIMES|EFS_FEATURE_CRASH|EFS_FEATURE_LINEAGE|EFS_FEATURE_HISTORY)) ||
       ((r->incompat&EFS_FEATURE_RANDOM_IDS) && !(r->incompat&EFS_FEATURE_NAMESPACE)) ||
       ((r->incompat&EFS_FEATURE_RECYCLE) && !(r->incompat&EFS_FEATURE_PINS)) ||
       ((r->incompat&EFS_FEATURE_HISTORY) &&
        (!(r->incompat&EFS_FEATURE_RECYCLE) || !(r->incompat&EFS_FEATURE_RANDOM_IDS))))
        return EFS_UNSUPPORTED;
    if(r->incompat&EFS_FEATURE_PINS) {
        if(last<=EFS_FIRST_DATA+EFS_PIN_SPAN+1) return EFS_FORMAT;
        last-=EFS_PIN_SPAN;
    }
    if(r->incompat&EFS_FEATURE_CRASH) {
        if(last<=EFS_FIRST_DATA+EFS_CRASH_BLOCKS+1) return EFS_FORMAT;
        last-=EFS_CRASH_BLOCKS;
    }
    r->compat=get(b+40,8); r->rocompat=get(b+48,8); r->readonly=r->rocompat!=0;
    const uint64_t incompat=r->incompat;
    efs_rc rc=load_tree(f,r,super->gen,base,last,0);
    if(!rc && (r->incompat!=incompat || r->namespace_mode!=namespace_mode(incompat) ||
               r->times!=!!(incompat&EFS_FEATURE_TIMES))) {
        r->gen=0;
        return EFS_FORMAT;
    }
    return rc;
}
/* The allocation boundary of the committed state: below the pins of the
   mounted root and below a reserved crash area. */
static uint64_t ordinary_boundary(const efs *f) {
    return f->dev.blocks-1-((f->cur.incompat&EFS_FEATURE_PINS)?EFS_PIN_SPAN:0);
}
static uint64_t boundary(const efs *f) {
    return ordinary_boundary(f)-(f->crash_reserved?EFS_CRASH_BLOCKS:0);
}
static int owns_from(const efs_root *r,uint64_t from);
static int runs_own_from(const efs_run *,unsigned,uint64_t);
/* Pins sit just below the last superblock, whether or not a crash area
   sits below them. */
static uint64_t pin_base(const efs *f,unsigned i) {
    return f->dev.blocks-1-EFS_PIN_SPAN+i*EFS_PIN_STRIDE;
}
static int same_pin(const efs_pin *a,const efs_pin *b) {
    return a->gen==b->gen && same(a->uuid,b->uuid,16) && same(a->digest,b->digest,32);
}
static int same_descriptor(const efs_pin *a,const efs_pin *b) {
    return same_pin(a,b) && a->managed==b->managed;
}
/* Roots other than the mounted one and the draft are kept as headers.
   Their blocks and identities are kept as maps and sorted sets, and their
   records are decoded into the slot when read. */
static void mark_in(efs *,uint64_t *,const efs_root *,int);
static unsigned map_words(const efs *f) {
    const uint64_t blocks=f->dev.blocks<EFS_MAX_BLOCKS?f->dev.blocks:EFS_MAX_BLOCKS;
    return (unsigned)((blocks+63)/64);
}
static int map_from(const efs *f,const uint64_t *map,uint64_t from) {
    for(uint64_t b=from;b<f->dev.blocks;b++) {
        if(!(b%64) && !map[b/64]) { b+=63; continue; }
        if(marked(map,b)) return 1;
    }
    return 0;
}
static uint64_t oid_prefix(const efs_oid *id) { return get(id->bytes,8); }
static unsigned add_oids(uint64_t *set,unsigned n,const efs_root *r) {
    if(!r->gen || r->namespace_mode!=EFS_NS_RANDOM128) return n;
    set[n++]=oid_prefix(&r->root_oid);
    for(unsigned i=0;i<r->nobj;i++) set[n++]=oid_prefix(&r->objects[i].oid);
    return n;
}
static void sift_u64(uint64_t *v,size_t at,size_t n) {
    for(;;) {
        size_t child=2*at+1;
        if(child>=n) return;
        if(child+1<n && v[child]<v[child+1]) ++child;
        if(v[at]>=v[child]) return;
        uint64_t t=v[at]; v[at]=v[child]; v[child]=t; at=child;
    }
}
static unsigned sort_unique(uint64_t *set,unsigned n) {
    for(size_t i=n/2;i--;) sift_u64(set,i,n);
    for(size_t i=n;i-->1;) { uint64_t t=set[0]; set[0]=set[i]; set[i]=t; sift_u64(set,0,i); }
    unsigned k=0;
    for(unsigned i=0;i<n;i++) if(!k || set[k-1]!=set[i]) set[k++]=set[i];
    return k;
}
static int oid_in(const uint64_t *set,unsigned n,const efs_oid *id) {
    const uint64_t x=oid_prefix(id);
    unsigned lo=0,hi=n;
    while(lo<hi) {
        const unsigned mid=lo+(hi-lo)/2;
        if(set[mid]==x) return 1;
        if(set[mid]<x) lo=mid+1; else hi=mid;
    }
    return 0;
}
/* r becomes the previous generation. */
static void set_prev(efs *f,const efs_root *r) {
    move(&f->prev,r,sizeof(f->prev));
    zero(f->prev_map,map_words(f)*sizeof(uint64_t));
    mark_in(f,f->prev_map,r,1);
    f->nprev_oids=sort_unique(f->prev_oids,add_oids(f->prev_oids,0,r));
}
static void add_pin(efs *f,const efs_root *r) {
    mark_in(f,f->pins_map,r,1);
    f->npin_oids=sort_unique(f->pin_oids,add_oids(f->pin_oids,f->npin_oids,r));
}
static void clear_lease_view(efs *f) {
    f->leased.gen=0; f->nlease_oids=0;
    zero(f->lease_map,map_words(f)*sizeof(uint64_t));
    if(f->slot_holds==EFS_SLOT_LEASED) f->slot_holds=EFS_SLOT_NONE;
}
/* Do the previous generation, a pin or the snapshot own a block at or
   after from? Is an identity in any of them? */
static int kept_own_from(const efs *f,uint64_t from) {
    return (f->prev.gen && map_from(f,f->prev_map,from)) || map_from(f,f->pins_map,from) ||
           (f->leased.gen && map_from(f,f->lease_map,from));
}
static int oid_kept(const efs *f,const efs_oid *id) {
    return oid_in(f->prev_oids,f->nprev_oids,id) || oid_in(f->pin_oids,f->npin_oids,id) ||
           (f->leased.gen && oid_in(f->lease_oids,f->nlease_oids,id));
}
/* A snapshot retains payload only for files it can read: those with a
   single binding inside its scope. scratch: an object's only binding plus
   one, or all ones if aliased. */
static void filter_snapshot(efs *f,efs_root *r,const char *scope) {
    for(unsigned i=0;i<r->nobj;i++) f->scratch[i]=0;
    for(unsigned j=0;j<r->n;j++) {
        const unsigned slot=object_slot(r,r->bindings[j].object);
        if(slot!=EFS_ENTRIES) f->scratch[slot]=f->scratch[slot]?UINT64_MAX:(uint64_t)j+1;
    }
    unsigned nrun=0;
    for(unsigned i=0;i<r->nobj;i++) {
        efs_object *o=&r->objects[i];
        const uint64_t only=f->scratch[i];
        const unsigned readable=o->kind==EFS_FILE && only && only!=UINT64_MAX &&
            within(scope,r->bindings[only-1].path);
        const unsigned from=o->first, nr=readable?o->nr:0;
        move(r->runs+nrun,r->runs+from,nr*sizeof(efs_run));
        o->first=nrun; o->nr=nr; nrun+=nr;
    }
    r->nrun=nrun;
}
static uint64_t ordinary_boundary(const efs *f);
static efs_rc load_head(efs *f,efs_root *r,const efs_head *h) {
    move(r,h,sizeof(*h));
    const unsigned expect[EFS_TREES]={h->n,h->nobj,h->nrun};
    const efs_rc rc=load_records(f,r,h->gen,ordinary_boundary(f),0,expect,0);
    if(rc) r->gen=0;
    return rc;
}
/* A root kept as a header, decoded into the slot. 0 if it is not
   retained or cannot be read. */
static const efs_root *full(efs *f,unsigned which) {
    const efs_head *h=which==EFS_SLOT_PREV?&f->prev:which==EFS_SLOT_LEASED?&f->leased:
                      &f->archived[which-EFS_SLOT_PIN];
    if(!h->gen) return 0;
    if(f->slot_holds==which && f->slot.gen==h->gen) return &f->slot;
    f->slot_holds=EFS_SLOT_NONE;
    if(load_head(f,&f->slot,h)) return 0;
    if(which==EFS_SLOT_LEASED) filter_snapshot(f,&f->slot,f->lease_scope);
    f->slot_holds=which;
    return &f->slot;
}
/* Rebuild the pins' blocks and identities after a retirement. */
static efs_rc refresh_pins(efs *f) {
    if(!f->pins_stale) return EFS_OK;
    zero(f->pins_map,map_words(f)*sizeof(uint64_t)); f->npin_oids=0;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(f->archived[i].gen) {
        const efs_root *r=full(f,EFS_SLOT_PIN+i);
        if(!r) return EFS_IO;
        add_pin(f,r);
    }
    f->pins_stale=0;
    return EFS_OK;
}
enum { PIN_IO=-2, PIN_BAD=-1, PIN_BLANK=0, PIN_SET=1, PIN_RETIRED=2 };
/* Return blank, live, retired, or suspect. An unreadable/ambiguous record must never
 * license reuse of blocks a once-published pin might own. */
static int load_pin_record(efs *f,unsigned index,unsigned copy,efs_pin *pin) {
    uint8_t *b=f->buf;
    uint64_t at=pin_base(f,index);
    if(!f->dev.read(f->dev.ctx,at+copy,b)) return PIN_IO;
    if(allzero(b,EFS_BLOCK)) return 0;
    int kind=checked(b,"EFSPIN03")?PIN_SET:
        ((f->cur.incompat&EFS_FEATURE_RECYCLE) &&
         checked(b,"EFSFREE3"))?PIN_RETIRED:PIN_BAD;
    const uint64_t managed=get(b+12,4);
    if(kind==PIN_BAD || get(b+8,4)!=index || managed>1 ||
       (managed && !(f->cur.incompat&EFS_FEATURE_RECYCLE)) ||
       !get(b+16,8) || get(b+24,8)!=at+2 ||
       !same(b+32,f->cur.id,16) || allzero(b+48,32) ||
       !allzero(b+80,CRC_AT-80)) return -1;
    pin->gen=get(b+16,8); move(pin->uuid,b+32,16); move(pin->digest,b+48,32);
    pin->managed=(unsigned)managed;
    return kind;
}
/* While mounting, the slot holds the previous generation; it is copied to
   the draft, free until the first begin, so that the slot can take pins. */
static void load_pins(efs *f) {
    copy_root(&f->overlay,&f->slot);
    const efs_root *prev=&f->overlay;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) {
        efs_pin a,b;
        int x=load_pin_record(f,i,0,&a), y=load_pin_record(f,i,1,&b);
        if(x==PIN_IO || y==PIN_IO) { f->pin_damaged=1; continue; }
        if(x==PIN_BLANK && y==PIN_BLANK) continue;
        const efs_pin *p=x>0?&a:&b;
        int kind=x>0?x:y;
        if(x>0 && y>0) {
            if(same_descriptor(&a,&b)) {
                /* A durable retirement supersedes either mirror of that identity. */
                kind=x>y?x:y;
            } else if(!(x==PIN_SET && y==PIN_RETIRED && a.gen>b.gen)) {
                /* Only publication writes a different generation, in copy 0 first. */
                f->pin_damaged=1; continue;
            }
        }
        if(kind==PIN_RETIRED) {
            if(p->gen>=f->cur.gen) f->pin_damaged=1;
            move(&f->retired[i],p,sizeof(*p));
            continue;
        }
        if(kind!=PIN_SET) { f->pin_damaged=1; continue; }
        efs_root *r=&f->slot;
        f->slot_holds=EFS_SLOT_NONE;
        uint8_t digest[32];
        if(load_tree(f,r,p->gen,pin_base(f,i)+2,f->data_end,digest) ||
           !same(digest,p->digest,32)) {
            f->pin_damaged=1; continue;
        }
        if(r->gen>f->cur.gen) {
            f->pin_damaged=1;
            if(r->namespace_mode==EFS_NS_RANDOM128 ||
               f->cur.namespace_mode==EFS_NS_RANDOM128) continue;
        }
        if((f->cur.gen && !namespace_agrees(r,&f->cur)) || (prev->gen && !namespace_agrees(r,prev))) {
            f->pin_damaged=1; continue;
        }
        move(&f->archived[i],r,sizeof(f->archived[i]));
        f->slot_holds=EFS_SLOT_PIN+i;
        move(&f->pins[i],p,sizeof(*p));
    }
    /* No trustworthy winner between two conflicting archives. Decide all
       conflicts before clearing any entry so slot order cannot pick one. */
    unsigned bad=0;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(f->pins[i].gen)
        for(unsigned j=0;j<i;j++) if(f->pins[j].gen) {
            const efs_root *ri=full(f,EFS_SLOT_PIN+i);
            if(!ri || load_head(f,&f->overlay,&f->archived[j]) || !namespace_agrees(ri,&f->overlay))
                bad|=(1u<<i)|(1u<<j);
        }
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(bad&(1u<<i)) {
        f->pins[i].gen=f->archived[i].gen=0; f->pin_damaged=1;
    }
    f->overlay.gen=0;
    f->pins_stale=1;
    if(refresh_pins(f)) f->pin_damaged=1;
}
static void invalidate_leases(efs *f) {
    clear_lease_view(f);
    f->snapshot_serial=0;
    f->nlease_runs=0;
    for(unsigned i=0;i<EFS_FILE_LEASES;i++) f->files_held[i].references=0;
}
efs_rc efs_mount_expected(efs *f,efs_device d,const uint8_t expected[16]) {
    f->ready=f->editing=f->touched=f->stream.state=0; f->dev=d; zero(&f->diag,sizeof(f->diag));
    invalidate_leases(f); f->entropy=0; f->entropy_ctx=0; f->clock=0; f->clock_ctx=0;
    f->quarantine=0; f->held=d; f->lineage_state=0;
    zero(f->lost_lineage,sizeof(f->lost_lineage));
    if(f->mount_serial==UINT64_MAX) return EFS_LIMIT;
    ++f->mount_serial;
    if(!d.read || d.blocks<=EFS_FIRST_DATA+1) return EFS_FORMAT;
    if(d.blocks>EFS_MAX_BLOCKS) return EFS_UNSUPPORTED;
    /* Only a read-only device can assert durable reads by omitting flush. */
    if(d.write && !d.flush) return EFS_UNSUPPORTED;
    efs_super supers[2]={0};
    /* Both roots load in full: slot 0 into cur, slot 1 into the slot. The
       mounted one ends in cur and the other in the slot. */
    efs_root *root[2]={&f->cur,&f->slot};
    f->slot_holds=EFS_SLOT_NONE;
    efs_rc a=load(f,0,root[0],&supers[0]), b=load(f,1,root[1],&supers[1]);
    if(a==EFS_IO || b==EFS_IO) return EFS_IO;
    if(a==EFS_UNSUPPORTED || b==EFS_UNSUPPORTED) return EFS_UNSUPPORTED;
    if(a && b) return EFS_FORMAT;
    if(!a && !b) {
        const efs_root *old=root[root[0]->gen>root[1]->gen];
        const efs_root *newer=root[old==root[0]];
        /* These features may be gained, never lost. */
        const uint64_t grows=EFS_FEATURE_NAMESPACE|EFS_FEATURE_RANDOM_IDS|EFS_FEATURE_TIMES|
                             EFS_FEATURE_CRASH|EFS_FEATURE_LINEAGE|EFS_FEATURE_HISTORY;
        if(!same(old->id,newer->id,16) || ((old->incompat^newer->incompat)&~grows) ||
           (old->times && !newer->times) ||
           (old->history.actor && !newer->history.actor) ||
           ((old->incompat&~newer->incompat)&(EFS_FEATURE_CRASH|EFS_FEATURE_LINEAGE)) ||
           (same(old->lineage,newer->lineage,16) ? old->lineage_since!=newer->lineage_since :
                                                 newer->lineage_since!=newer->gen) ||
           !namespace_sequence(old,newer)) return EFS_FORMAT;
    }
    if(!a && !b && (root[0]->gen==root[1]->gen ||
       (root[0]->gen>root[1]->gen? root[0]->gen-root[1]->gen :
                                     root[1]->gen-root[0]->gen)!=1)) return EFS_FORMAT;
    const int policy_readonly=(!a && root[0]->readonly) || (!b && root[1]->readonly);
    f->active=a || (!b && root[1]->gen>root[0]->gen);
    if(f->active) {
        copy_root(&f->overlay,&f->cur); copy_root(&f->cur,&f->slot); copy_root(&f->slot,&f->overlay);
    }
    const efs_root *active=&f->cur;
    if(expected && !same(active->id,expected,16)) return EFS_FORMAT;
    /* Never allocate from an older identity watermark. A valid older
       superblock may point at a bank reused by an unpublished prepare;
       that is not rollback. Consider a damaged first activation too. */
    unsigned alternate=1-f->active;
    const efs_super *other=&supers[alternate];
    int namespace_recovery=0;
    const int suspect=(a || b) && (!other->gen || other->gen>=active->gen ||
                                   !same(active->id,f->slot.id,16));
    /* A newer publication may have been lost only if the other superblock
       was ever written: a blank one (a fresh volume's unused slot, or a
       commit cut before its publication point) published nothing. */
    f->newer_lost=0;
    if(suspect) {
        if(!d.read(d.ctx,super_block(f,alternate),f->buf)) return EFS_IO;
        for(unsigned i=0;i<EFS_BLOCK && !f->newer_lost;i++) f->newer_lost=f->buf[i]!=0;
    }
    const efs_root *lost=&f->slot;
    if(f->newer_lost && other->gen>active->gen && other->lineage_marked &&
       same(active->id,lost->id,sizeof(active->id)))
        move(f->lost_lineage,lost->lineage,sizeof(f->lost_lineage));
    if(suspect) {
        namespace_recovery=active->namespace_mode || other->namespace_hint;
        /* A blank superblock may be a lost publication, so it still counts.
           But when the other bank's root block is blank as well, nothing
           was ever prepared there either: a fresh volume that starts with
           stable identities has no newer watermark to protect. */
        if(namespace_recovery && !f->newer_lost) {
            if(!d.read(d.ctx,root_block(alternate),f->buf)) return EFS_IO;
            int blank=1;
            for(unsigned i=0;i<EFS_BLOCK && blank;i++) blank=f->buf[i]==0;
            if(blank) namespace_recovery=0;
        }
        if(!namespace_recovery && !other->gen) {
            if(!d.read(d.ctx,root_block(alternate),f->buf)) return EFS_IO;
            namespace_recovery=checked(f->buf,"EFSROOT3") &&
                ((get(f->buf+28,4)&0xffu)==EFS_NS_SEQUENTIAL || (get(f->buf+28,4)&0xffu)==EFS_NS_RANDOM128) && get(f->buf+8,8)>=active->gen;
        }
    }
    /* A valid cached root is not evidence of durability. Fence the device
       before offering any view, even a policy-read-only view, to callers.
       A device without a flush must supply already durable read data. */
    if(d.flush && !d.flush(d.ctx)) {
        f->diag.reason=EFS_DIAG_RECOVERY_FENCE; f->diag.must_remount=1;
        return EFS_IO;
    }

    f->pin_damaged=0;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) f->retired[i].gen=f->pins[i].gen=f->archived[i].gen=0;
    set_prev(f,&f->slot);
    f->slot_holds=f->slot.gen?EFS_SLOT_PREV:EFS_SLOT_NONE;
    zero(f->pins_map,map_words(f)*sizeof(uint64_t)); f->npin_oids=0; f->pins_stale=0;
    /* Keep a reservation recovery cannot rule out: the first root with the
       crash area may be the damaged one, and the older root then mounted
       must not hand those blocks to ordinary files. */
    f->crash_reserved=!!(f->cur.incompat&EFS_FEATURE_CRASH) ||
                      supers[0].crash_hint || supers[1].crash_hint;
    /* A damaged superblock may claim an area that cannot fit at all. */
    if(ordinary_boundary(f)<=EFS_FIRST_DATA+EFS_CRASH_BLOCKS+1) f->crash_reserved=0;
    f->data_end=boundary(f);
    if(f->cur.incompat&EFS_FEATURE_PINS) load_pins(f);
    if(namespace_recovery || f->pin_damaged || policy_readonly) {
        f->dev.write=0; f->dev.flush=0;
    }
    /* Only the namespace quarantine can be lifted by accepting the
       survivor; pin damage and read-only feature flags are separate. */
    f->quarantine=namespace_recovery && !f->pin_damaged && !policy_readonly && d.write;
    f->lineage_state=f->newer_lost?1:0;
    f->ready=1; return EFS_OK;
}
efs_rc efs_mount(efs *f,efs_device d) { return efs_mount_expected(f,d,0); }
uint64_t efs_generation(const efs *f) { return f->ready?f->cur.gen:0; }
efs_rc efs_begin(efs *f,const char *scope) {
    if(!f->ready || f->editing) return EFS_STATE;
    unsigned n=pathlen(scope);
    if(!n) return EFS_PATH_ERROR;
    const efs_root *r=&f->cur;
    if(n>1) {
        const efs_object *a=lookup(r,scope);
        if(!a) return EFS_MISSING;
        if(a->kind!=EFS_DIR) return EFS_KIND;
    }
    move(f->scope,scope,n+1);
    copy_root(&f->overlay,r);
    zero(&f->overlay.history,sizeof(f->overlay.history));
    f->restore_source=0;
    f->data_end=boundary(f);
    /* A reservation kept through recovery is written back with the next
       publication, unless a retained tree already reaches into the area
       (then it stays reserved in memory only). */
    if(f->crash_reserved && !(f->overlay.incompat&EFS_FEATURE_CRASH)) {
        int owned=owns_from(&f->cur,f->data_end) || kept_own_from(f,f->data_end);
        owned|=runs_own_from(f->lease_runs,f->nlease_runs,f->data_end);
        if(!owned) f->overlay.incompat|=EFS_FEATURE_CRASH;
    }
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++) f->dirty[i].used=0;
    f->nreplaced=0;
    f->editing=1; f->touched=0; f->stream.state=0; return EFS_OK;
}
void efs_discard(efs *f) {
    f->editing=f->stream.state=0;
    f->restore_source=0;
    if(f->ready) f->data_end=boundary(f); /* an abandoned enable reserves nothing */
}
static efs_rc path_check(const efs *f,unsigned work,const char *path) {
    if(!f->ready || (work && !f->editing)) return EFS_STATE;
    if(!pathlen(path) || (work && !within(f->scope,path))) return EFS_PATH_ERROR;
    return EFS_OK;
}
int efs_entry(const efs *f,unsigned work,unsigned index,efs_entry_info *out) {
    if(!out || !f->ready || (work && !f->editing)) return 0;
    const efs_root *r=work?&f->overlay:&f->cur;
    for(unsigned i=0;i<r->n;i++) {
        const efs_binding *b=&r->bindings[i];
        if((!work || within(f->scope,b->path)) && !index--) {
            const unsigned slot=object_slot(r,b->object);
            if(slot==EFS_ENTRIES) return 0;
            const efs_object *obj=&r->objects[slot];
            move(out->path,b->path,EFS_PATH); out->size=obj->size; out->kind=obj->kind; out->nr=obj->nr;
            return 1;
        }
    }
    return 0;
}
void efs_set_entropy(efs *f,efs_entropy entropy,void *ctx) {
    f->entropy=entropy; f->entropy_ctx=ctx;
}
void efs_set_clock(efs *f,efs_clock clock,void *ctx) {
    f->clock=clock; f->clock_ctx=ctx;
}
static uint64_t clock_now(const efs *f) { return f->clock?f->clock(f->clock_ctx):0; }
static int oid_retained(const efs_root *r,const efs_oid *candidate) {
    return r->gen && r->namespace_mode==EFS_NS_RANDOM128 && oid_used(r,candidate,r->nobj);
}
static efs_rc new_oid(const efs *f,efs_oid *out,const efs_oid *staged,unsigned n) {
    if(!f->entropy) return EFS_UNSUPPORTED;
    for(unsigned i=0;i<8;i++) {
        efs_oid id={{0}};
        if(!f->entropy(f->entropy_ctx,id.bytes)) return EFS_IO;
        if(allzero(id.bytes,sizeof(id.bytes)) || oid_retained(&f->overlay,&id) ||
           oid_retained(&f->cur,&id) || oid_kept(f,&id)) continue;
        unsigned used=0;
        for(unsigned k=0;k<EFS_FILE_LEASES;k++) {
            const efs_file_lease *held=&f->files_held[k];
            if(held->references && held->namespace_mode==EFS_NS_RANDOM128)
                used|=same(held->root_oid.bytes,id.bytes,sizeof(id.bytes)) ||
                      same(held->object.oid.bytes,id.bytes,sizeof(id.bytes));
        }
        for(unsigned k=0;k<n;k++) used|=same(staged[k].bytes,id.bytes,sizeof(id.bytes));
        if(!used) { *out=id; return EFS_OK; }
    }
    return EFS_IO;
}
efs_rc efs_create(efs *f,const char *path,unsigned kind) {
    efs_rc rc=path_check(f,1,path);
    if(rc) return rc;
    if(kind!=EFS_FILE && kind!=EFS_DIR) return EFS_KIND;
    if(!path[1]) return EFS_EXISTS;
    unsigned len=pathlen(path);
    efs_root *r=&f->overlay;
    unsigned at=seek(r,path);
    if(at<r->n && !order(r->bindings[at].path,path)) return EFS_EXISTS;
    uint64_t parent=binding_parent(r,path,leaf_offset(path,len));
    if(!parent) return EFS_MISSING;
    if(r->n==EFS_ENTRIES || r->next_object==UINT64_MAX)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_ENTRIES,r->n+1,r->n);
    efs_object entry={.id=r->next_object,.kind=kind};
    if(r->namespace_mode==EFS_NS_RANDOM128) {
        rc=new_oid(f,&entry.oid,0,0);
        if(rc) return rc;
    }
    uint64_t id=r->next_object++;
    move(&r->objects[r->nobj++],&entry,sizeof(entry));
    insert_binding(r,at,path,len,parent,id);
    f->touched=1; return EFS_OK;
}
static unsigned binding_count(const efs_root *r,uint64_t object) {
    unsigned n=0;
    for(unsigned i=0;i<r->n;i++) if(r->bindings[i].object==object) ++n;
    return n;
}
efs_rc efs_unlink(efs *f,const char *path) {
    efs_rc rc=path_check(f,1,path);
    if(rc) return rc;
    if(!order(f->scope,path)) return EFS_STATE;
    efs_root *r=&f->overlay;
    unsigned at=seek(r,path);
    if(at==r->n || order(r->bindings[at].path,path)) return EFS_MISSING;
    uint64_t id=r->bindings[at].object;
    if(f->stream.state && f->stream.object==id) return EFS_STATE;
    unsigned slot=object_slot(r,id);
    if(slot==EFS_ENTRIES) return EFS_STATE;
    if(r->objects[slot].kind==EFS_DIR)
        for(unsigned i=0;i<r->n;i++)
            if(r->bindings[i].parent==id) return EFS_STATE;
    --r->n;
    for(unsigned i=at;i<r->n;i++)
        move(&r->bindings[i],&r->bindings[i+1],sizeof(efs_binding));
    if(!binding_count(r,id)) {
        for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
            if(f->dirty[i].used && f->dirty[i].object==id) f->dirty[i].used=0;
        --r->nobj;
        for(unsigned i=slot;i<r->nobj;i++) move(&r->objects[i],&r->objects[i+1],sizeof(efs_object));
    }
    f->touched=1; return EFS_OK;
}
efs_rc efs_namespace_enable(efs *f) {
    if(!f->ready || !f->editing || f->stream.state) return EFS_STATE;
    if(f->scope[1]) return EFS_DENIED;
    efs_root *r=&f->overlay;
    if(r->namespace_mode==EFS_NS_RANDOM128) return EFS_OK;
    /* Prepare every identity before changing the draft. Failed entropy
       leaves paths, prior edits and the original namespace mode intact. */
    efs_oid *ids=f->oids;
    for(unsigned i=0;i<=r->nobj;i++) {
        efs_rc rc=new_oid(f,&ids[i],ids,i);
        if(rc) return rc;
    }
    r->root_oid=ids[0];
    for(unsigned i=0;i<r->nobj;i++) r->objects[i].oid=ids[i+1];
    r->incompat|=EFS_FEATURE_NAMESPACE|EFS_FEATURE_RANDOM_IDS;
    r->namespace_mode=EFS_NS_RANDOM128;
    f->touched=1;
    return EFS_OK;
}
efs_rc efs_times_enable(efs *f) {
    if(!f->ready || !f->editing || f->stream.state) return EFS_STATE;
    if(f->scope[1]) return EFS_DENIED;
    efs_root *r=&f->overlay;
    if(r->times) return EFS_OK;
    /* A volume that will record times must start with a clock that has one. */
    if(!clock_now(f)) return EFS_UNSUPPORTED;
    for(unsigned i=0;i<r->nobj;i++) r->objects[i].created=r->objects[i].modified=0;
    r->incompat|=EFS_FEATURE_TIMES;
    r->times=1;
    f->touched=1;
    return EFS_OK;
}
static int runs_own_from(const efs_run *runs,unsigned nr,uint64_t from) {
    for(unsigned i=0;i<nr;i++)
        if(runs[i].physical+runs[i].count>from) return 1;
    return 0;
}
static int layout_own_from(const efs_layout *l,uint64_t from) {
    for(unsigned t=0;t<EFS_TREES;t++) {
        for(unsigned i=0;i<l->nindex[t];i++) if(l->index[t][i].block>=from) return 1;
        for(unsigned i=0;i<l->nleaf[t];i++) if(l->leaf[leaf_base[t]+i].block>=from) return 1;
    }
    return 0;
}
static int owns_from(const efs_root *r,uint64_t from) {
    return r->gen && (runs_own_from(r->runs,r->nrun,from) || layout_own_from(&r->layout,from));
}
efs_rc efs_crash_enable(efs *f) {
    if(!f->ready || !f->editing || f->stream.state) return EFS_STATE;
    if(f->scope[1]) return EFS_DENIED;
    efs_root *r=&f->overlay;
    if(r->incompat&EFS_FEATURE_CRASH) {
        /* Reserved through recovery but not yet in the mounted root:
           publish it now. */
        if(!(f->cur.incompat&EFS_FEATURE_CRASH)) f->touched=1;
        return EFS_OK;
    }
    /* Nothing else in the draft: its pages would be placed by the old
       boundary at commit. */
    if(f->touched) return EFS_STATE;
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++) if(f->dirty[i].used) return EFS_STATE;
    if(ordinary_boundary(f)<=EFS_FIRST_DATA+EFS_CRASH_BLOCKS+1) return EFS_LIMIT;
    const uint64_t end=ordinary_boundary(f)-EFS_CRASH_BLOCKS;
    int owned=owns_from(&f->cur,end) || owns_from(r,end) || kept_own_from(f,end);
    owned|=runs_own_from(f->lease_runs,f->nlease_runs,end);
    if(owned) return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,EFS_CRASH_BLOCKS,0);
    r->incompat|=EFS_FEATURE_CRASH;
    /* This draft allocates below the area; discarding it restores the
       committed boundary, and committing it makes the reservation
       committed state. */
    f->data_end=end;
    f->touched=1;
    return EFS_OK;
}
efs_rc efs_crash_area(const efs *f,uint64_t *base,uint64_t *blocks) {
    /* A hint can restrict allocation, never authorize raw writes. Even
       a checksum-valid surviving tree can still own the hinted blocks.
       Only a mounted publication which reserves the area exposes it. */
    if(!f->ready || !(f->cur.incompat&EFS_FEATURE_CRASH)) return EFS_UNSUPPORTED;
    *base=ordinary_boundary(f)-EFS_CRASH_BLOCKS;
    *blocks=EFS_CRASH_BLOCKS;
    return EFS_OK;
}
int efs_namespace_quarantined(const efs *f) { return f->ready && f->quarantine; }
int efs_view_may_be_rolled_back(const efs *f) { return f->ready && f->newer_lost; }
static efs_rc lineage_draw(efs *f) {
    if(f->lineage_state!=1) return EFS_OK;
    if(!f->entropy) return EFS_UNSUPPORTED;
    uint8_t candidate[16]={0};
    if(!f->entropy(f->entropy_ctx,candidate) || allzero(candidate,sizeof(candidate)) ||
       same(candidate,f->cur.lineage,sizeof(candidate)) ||
       same(candidate,f->lost_lineage,sizeof(candidate))) return EFS_IO;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++)
        if(f->archived[i].gen && same(candidate,f->archived[i].lineage,sizeof(candidate)))
            return EFS_IO;
    move(f->next_lineage,candidate,sizeof(candidate));
    f->lineage_state=2;
    return EFS_OK;
}
efs_rc efs_lineage(efs *f,uint8_t out[16],uint64_t *since) {
    if(!f->ready || !out) return EFS_STATE;
    efs_rc rc=lineage_draw(f);
    if(rc) return rc;
    const efs_root *r=&f->cur;
    move(out,f->lineage_state?f->next_lineage:r->lineage,16);
    if(since) *since=f->lineage_state?0:r->lineage_since;
    return EFS_OK;
}
int efs_lineage_current(const efs *f,const uint8_t lineage[16]) {
    if(!f->ready || f->lineage_state==1 || !lineage) return 0;
    return same(lineage,f->lineage_state?f->next_lineage:f->cur.lineage,16);
}
int efs_lineage_changed(const efs *f) {
    return f->ready && (f->lineage_state || (f->cur.incompat&EFS_FEATURE_LINEAGE));
}
/* Republish the surviving root as the next generation. The commit writes
   the other bank and superblock, replacing the damaged copies, so the next
   mount sees two valid adjacent generations and is writable again.
   Sequential-ID volumes stay refused: their IDs may have left the volume,
   so reusing their counter after a lost publication is unsafe. Random IDs
   are drawn fresh, and locators are internal, but as defence in depth the
   locator watermark is still raised past any readable damaged root. */
efs_rc efs_namespace_accept_surviving(efs *f,efs_prepublished hook,void *arg) {
    if(!f->ready || f->editing || f->stream.state) return EFS_STATE;
    if(!f->quarantine) return EFS_STATE;
    if(!f->held.write || !f->held.flush) return EFS_UNSUPPORTED;
    const efs_root *active=&f->cur;
    if(active->namespace_mode==EFS_NS_SEQUENTIAL) return EFS_UNSUPPORTED;
    uint64_t watermark=active->next_object;
    if(active->namespace_mode) {
        uint8_t *b=f->buf;
        if(!f->held.read(f->held.ctx,root_block(1-f->active),b)) return EFS_IO;
        const unsigned mode=(unsigned)get(b+28,4)&0xffu;
        if(checked(b,"EFSROOT3") && get(b+8,8)>=active->gen &&
           (mode==EFS_NS_SEQUENTIAL || mode==EFS_NS_RANDOM128)) {
            const uint64_t seen=get(b+R_NEXT,8);
            if(seen>watermark && seen<UINT64_MAX) watermark=seen;
        }
    }
    f->dev.write=f->held.write; f->dev.flush=f->held.flush;
    efs_rc rc=efs_begin(f,"/");
    if(!rc) {
        if(active->namespace_mode) f->overlay.next_object=watermark;
        f->touched=1;
        rc=efs_commit(f,hook,arg);
    }
    if(rc) {
        /* Never leave writes enabled on a volume still in quarantine. */
        efs_discard(f);
        f->dev.write=0; f->dev.flush=0;
        return rc;
    }
    f->quarantine=0; f->newer_lost=0;
    return EFS_OK;
}
static efs_rc namespace_edit(const efs *f,const char *from,const char *to) {
    efs_rc rc=path_check(f,1,from);
    if(rc) return rc;
    if(f->scope[1]) return EFS_DENIED;
    if(!f->overlay.namespace_mode) return EFS_UNSUPPORTED;
    if(!from[1] || path_check(f,1,to) || !to[1]) return EFS_PATH_ERROR;
    return EFS_OK;
}
efs_rc efs_link(efs *f,const char *from,const char *to) {
    efs_rc rc=namespace_edit(f,from,to);
    if(rc) return rc;
    efs_root *r=&f->overlay;
    unsigned src=seek(r,from), at=seek(r,to), len=pathlen(to);
    if(src==r->n || order(r->bindings[src].path,from)) return EFS_MISSING;
    if(at<r->n && !order(r->bindings[at].path,to)) return EFS_EXISTS;
    uint64_t parent=binding_parent(r,to,leaf_offset(to,len)), id=r->bindings[src].object;
    if(!parent) return EFS_MISSING;
    if(parent!=r->bindings[src].parent) return EFS_DENIED;
    const unsigned slot=object_slot(r,id);
    if(slot==EFS_ENTRIES) return EFS_STATE;
    if(r->objects[slot].kind!=EFS_FILE) return EFS_KIND;
    if(r->n==EFS_ENTRIES) return diagnostic(f,EFS_LIMIT,EFS_DIAG_ENTRIES,r->n+1,r->n);
    insert_binding(r,at,to,len,parent,id);
    f->touched=1; return EFS_OK;
}
efs_rc efs_rename(efs *f,const char *from,const char *to) {
    efs_rc rc=namespace_edit(f,from,to);
    if(rc) return rc;
    efs_root *r=&f->overlay;
    unsigned old_len=pathlen(from), len=pathlen(to);
    /* Keep both operands stable even if they point into the overlay. */
    char source[EFS_PATH], target[EFS_PATH];
    move(source,from,old_len+1); move(target,to,len+1);
    from=source; to=target;
    unsigned src=seek(r,from), dst=seek(r,to);
    if(src==r->n || order(r->bindings[src].path,from)) return EFS_MISSING;
    if(src==dst && !order(from,to)) return EFS_OK;
    if(dst<r->n && !order(r->bindings[dst].path,to)) return EFS_EXISTS;
    if(within(from,to)) return EFS_PATH_ERROR;
    uint64_t id=r->bindings[src].object, parent=binding_parent(r,to,leaf_offset(to,len));
    if(!parent) return EFS_MISSING;
    if(parent!=r->bindings[src].parent && binding_count(r,id)>1) return EFS_DENIED;
    /* Bounds-check every projected path before modifying any binding. A
       missing destination means there is no colliding destination subtree. */
    for(unsigned i=0;i<r->n;i++) if(within(from,r->bindings[i].path))
        if(pathlen(r->bindings[i].path)-old_len+len>=EFS_PATH) return EFS_PATH_ERROR;
    for(unsigned i=0;i<r->n;i++) if(within(from,r->bindings[i].path)) {
        efs_binding *b=&r->bindings[i];
        char path[EFS_PATH];
        unsigned suffix=pathlen(b->path)-old_len;
        move(path,to,len); move(path+len,b->path+old_len,suffix);
        fill_binding(b,path,len+suffix,i==src?parent:b->parent,b->object);
    }
    for(unsigned i=1;i<r->n;i++) {
        efs_binding b;
        move(&b,&r->bindings[i],sizeof(b));
        unsigned j=i;
        while(j && order(r->bindings[j-1].path,b.path)>0) {
            move(&r->bindings[j],&r->bindings[j-1],sizeof(b)); --j;
        }
        move(&r->bindings[j],&b,sizeof(b));
    }
    f->touched=1; return EFS_OK;
}
static efs_dirty *dirty_at(efs *f,uint64_t object,uint32_t page) {
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
        if(f->dirty[i].used && f->dirty[i].page==page && f->dirty[i].object==object)
            return &f->dirty[i];
    return 0;
}
static uint64_t runs_mapped(const efs_run *runs,const efs_object *a,uint32_t page) {
    unsigned lo=0, hi=a->nr;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        const efs_run *x=&runs[a->first+mid];
        if(page<x->logical) { hi=mid; continue; }
        lo=mid+1;
        if(page>=x->logical && page-x->logical<x->count) return x->physical+(page-x->logical);
    }
    return 0;
}
static uint64_t mapped(const efs_root *r,const efs_object *a,uint32_t page) {
    return runs_mapped(r->runs,a,page);
}
static int read_page(efs *f,const efs_run *runs,const efs_object *a,uint32_t page,uint8_t *b) {
    uint64_t p=runs_mapped(runs,a,page);
    if(p) return f->dev.read(f->dev.ctx,p,b);
    zero(b,EFS_BLOCK); return 1;
}
unsigned efs_pin_available(const efs *f) {
    if(!f->ready || !f->dev.write || !f->dev.flush ||
       !(f->cur.incompat&EFS_FEATURE_PINS)) return 0;
    unsigned n=0;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(!f->pins[i].gen) ++n;
    return n;
}
int efs_has_pin(const efs *f,uint64_t gen) {
    if(f->ready && gen)
        for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(f->pins[i].gen==gen) return 1;
    return 0;
}
/* Read-only callers still fill the slot: it is a cache of decoded roots. */
static const efs_root *view(const efs *cf,unsigned work,uint64_t version) {
    efs *f=(efs *)cf;
    if(!f->ready) return 0;
    if(work) return f->editing?&f->overlay:0;
    if(!version || version==f->cur.gen) return &f->cur;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) if(f->pins[i].gen==version) return full(f,EFS_SLOT_PIN+i);
    if(f->prev.gen==version) return full(f,EFS_SLOT_PREV);
    return 0;
}
const efs_root *efs_retained_root(efs *f,uint64_t generation) {
    return generation?view(f,0,generation):0;
}
efs_rc efs_identity(const efs *f,unsigned work,uint64_t version,const char *path,efs_oid *id) {
    efs_rc rc=path_check(f,work,path);
    if(rc || !id) return rc?rc:EFS_STATE;
    const efs_root *r=view(f,work,version);
    if(!r) return EFS_STALE;
    if(r->namespace_mode!=EFS_NS_RANDOM128) return EFS_UNSUPPORTED;
    if(!path[1]) { *id=r->root_oid; return EFS_OK; }
    const efs_object *o=lookup(r,path);
    if(!o) return EFS_MISSING;
    *id=o->oid; return EFS_OK;
}

efs_rc efs_stat(const efs *f,unsigned work,uint64_t version,const char *path,efs_info *out) {
    efs_rc rc=path_check(f,work,path);
    if(rc || !out) return rc?rc:EFS_STATE;
    const efs_root *r=view(f,work,version);
    if(!r) return EFS_STALE;
    if(!path[1]) { *out=(efs_info){0,EFS_DIR,0,0,r->times}; return EFS_OK; }
    const efs_object *a=lookup(r,path);
    if(!a) return EFS_MISSING;
    *out=(efs_info){a->size,a->kind,a->created,a->modified,r->times}; return EFS_OK;
}
efs_rc efs_published(const efs *f,uint64_t version,uint64_t *out) {
    if(!out) return EFS_STATE;
    const efs_root *r=view(f,0,version);
    if(!r) return f->ready?EFS_STALE:EFS_STATE;
    if(!r->times) return EFS_UNSUPPORTED;
    *out=r->published; return EFS_OK;
}
static efs_rc read_object(efs *f,unsigned work,const efs_run *runs,const efs_object *a,
                          uint64_t pos,void *out,size_t n,size_t *got) {
    if(!got || (!out && n)) return EFS_STATE;
    *got=0;
    if(a->kind!=EFS_FILE) return EFS_KIND;
    while(n && pos<a->size) {
        unsigned off=(unsigned)(pos%EFS_BLOCK),take=EFS_BLOCK-off;
        uint32_t page=(uint32_t)(pos/EFS_BLOCK);
        if(take>n) take=(unsigned)n;
        if(take>a->size-pos) take=(unsigned)(a->size-pos);
        efs_dirty *d=work?dirty_at(f,a->id,page):0;
        if(!d) {
            int ok=work && f->stream.state==2 && a->id==f->stream.object?
                f->dev.read(f->dev.ctx,f->stream.base+page,f->buf):read_page(f,runs,a,page,f->buf);
            if(!ok) return EFS_IO;
        }
        move((uint8_t *)out+*got,(d?f->pages[d-f->dirty]:f->buf)+off,take);
        *got+=take; pos+=take; n-=take;
    }
    return EFS_OK;
}
static efs_rc read_view(efs *f,unsigned work,uint64_t version,const char *path,uint64_t pos,
                        void *out,size_t n,size_t *got,const efs_root *exact) {
    if(!got || (!out && n)) return EFS_STATE;
    *got=0;
    efs_rc rc=path_check(f,work,path);
    if(rc) return rc;
    const efs_root *r=exact?exact:view(f,work,version);
    if(!r) return EFS_STALE;
    const efs_object *a=lookup(r,path);
    if(!a) return EFS_MISSING;
    return read_object(f,work,r->runs,a,pos,out,n,got);
}
/* Boot-history images have a fixed slot size and no capability consumer. */
#ifndef EIDOLON_BOOTFS
static efs_rc target_path(const efs *f,const char *path,unsigned kind,efs_target *out) {
    if(!out) return EFS_STATE;
    *out=(efs_target){0};
    if(f->ready && f->lineage_state==1) return EFS_UNSUPPORTED;
    efs_rc rc=path_check(f,0,path);
    if(rc) return rc;
    const efs_root *r=view(f,0,0);
    if(!r || efs_namespace_quarantined(f)) return EFS_STALE;
    if(r->namespace_mode!=EFS_NS_RANDOM128) return EFS_UNSUPPORTED;
    if(!path[1]) return EFS_KIND;
    const efs_object *o=lookup(r,path);
    if(!o) return EFS_MISSING;
    if(o->kind!=kind) return EFS_KIND;
    move(out->volume,r->id,sizeof(out->volume));
    move(out->lineage,f->lineage_state?f->next_lineage:r->lineage,sizeof(out->lineage));
    out->root=r->root_oid;
    out->object=o->oid;
    out->minimum_generation=r->gen;
    return EFS_OK;
}
efs_rc efs_target_file(const efs *f,const char *path,efs_target *out) {
    return target_path(f,path,EFS_FILE,out);
}
efs_rc efs_target_directory(const efs *f,const char *path,efs_target *out) {
    return target_path(f,path,EFS_DIR,out);
}
efs_rc efs_directory_current(const efs *f,const char *path,const efs_target *expected) {
    efs_target now;
    efs_rc rc=efs_target_directory(f,path,&now);
    if(rc) return rc;
    return expected && expected->minimum_generation && now.minimum_generation>=expected->minimum_generation &&
        same(expected->volume,now.volume,16) && same(expected->lineage,now.lineage,16) &&
        same(expected->root.bytes,now.root.bytes,16) && same(expected->object.bytes,now.object.bytes,16)
        ? EFS_OK : EFS_STALE;
}
/* Scoped clients must not follow aliases that could affect objects named
   elsewhere. For now even a second binding inside the grant is refused. */
efs_rc efs_single_file(const efs *f,unsigned work,const char *path) {
    efs_rc rc=path_check(f,work,path);
    if(rc) return rc;
    const efs_root *r=view(f,work,0);
    uint64_t id=binding_lookup(r,path);
    unsigned i=object_slot(r,id);
    if(i==EFS_ENTRIES) return EFS_MISSING;
    if(r->objects[i].kind!=EFS_FILE) return EFS_KIND;
    return binding_count(r,id)==1?EFS_OK:EFS_DENIED;
}
static efs_rc target_object(const efs *f,const efs_target *target,
                             const efs_root **root,const efs_object **item) {
    const efs_root *r=view(f,0,0);
    if(!target || !target->minimum_generation) return EFS_STATE;
    if(!r || efs_namespace_quarantined(f) || r->gen<target->minimum_generation ||
       r->namespace_mode!=EFS_NS_RANDOM128 ||
       !same(r->id,target->volume,sizeof(r->id)) ||
       !efs_lineage_current(f,target->lineage) ||
       !same(r->root_oid.bytes,target->root.bytes,sizeof(r->root_oid.bytes))) return EFS_STALE;
    for(unsigned i=0;i<r->nobj;i++) {
        const efs_object *o=&r->objects[i];
        if(same(o->oid.bytes,target->object.bytes,sizeof(o->oid.bytes))) {
            if(o->kind!=EFS_FILE) return EFS_KIND;
            *root=r; *item=o;
            return EFS_OK;
        }
    }
    return EFS_STALE;
}
efs_rc efs_target_stat(const efs *f,const efs_target *target,efs_info *info) {
    if(!info) return EFS_STATE;
    *info=(efs_info){0};
    const efs_root *r;
    const efs_object *o;
    efs_rc rc=target_object(f,target,&r,&o);
    if(!rc) *info=(efs_info){o->size,o->kind,o->created,o->modified,r->times};
    return rc;
}
efs_rc efs_target_read(efs *f,const efs_target *target,uint64_t pos,
                        void *out,size_t n,size_t *got) {
    if(!got || (!out && n)) return EFS_STATE;
    *got=0;
    const efs_root *r;
    const efs_object *o;
    efs_rc rc=target_object(f,target,&r,&o);
    return rc?rc:read_object(f,0,r->runs,o,pos,out,n,got);
}
#endif
efs_rc efs_read(efs *f,unsigned work,const char *path,uint64_t pos,void *out,size_t n,size_t *got) {
    return read_view(f,work,0,path,pos,out,n,got,0);
}
efs_rc efs_read_version(efs *f,uint64_t generation,const char *path,uint64_t pos,
                        void *out,size_t n,size_t *got) {
    return read_view(f,0,generation,path,pos,out,n,got,0);
}
efs_rc efs_read_pin(efs *f,const efs_pin *pin,const char *path,uint64_t pos,
                    void *out,size_t n,size_t *got) {
    if(!f->ready || !pin || !pin->gen) return EFS_STATE;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++)
        if(same_pin(&f->pins[i],pin)) {
            const efs_root *r=full(f,EFS_SLOT_PIN+i);
            return r?read_view(f,0,0,path,pos,out,n,got,r):EFS_IO;
        }
    return EFS_STALE;
}
efs_rc efs_lease_open(efs *f,const char *path,uint64_t *serial,efs_info *info) {
    efs_rc rc=path_check(f,0,path);
    if(rc) return rc;
    if(!serial || !info || f->editing) return EFS_STATE;
    if(f->lease_serial==UINT64_MAX) return EFS_LIMIT;
    const efs_root *root=&f->cur;
    const efs_object *item=lookup(root,path);
    if(!item) return EFS_MISSING;
    if(item->kind!=EFS_FILE) return EFS_KIND;
    unsigned slot=0;
    while(slot<EFS_FILE_LEASES && f->files_held[slot].references) ++slot;
    if(slot==EFS_FILE_LEASES || item->nr>EFS_LEASE_EXTENTS-f->nlease_runs) return EFS_LIMIT;
    efs_file_lease *held=&f->files_held[slot];
    held->object=*item;
    held->object.first=f->nlease_runs;
    held->namespace_mode=root->namespace_mode;
    held->root_oid=root->root_oid;
    move(f->lease_runs+f->nlease_runs,root->runs+item->first,item->nr*sizeof(efs_run));
    f->nlease_runs+=item->nr;
    held->gen=root->gen;
    held->times=root->times;
    held->serial=*serial=++f->lease_serial;
    held->references=1;
    *info=(efs_info){item->size,item->kind,item->created,item->modified,root->times};
    return EFS_OK;
}
static unsigned file_lease_slot(const efs *f,uint64_t serial) {
    if(f->ready && serial)
        for(unsigned i=0;i<EFS_FILE_LEASES;i++)
            if(f->files_held[i].references && f->files_held[i].serial==serial) return i;
    return EFS_FILE_LEASES;
}
efs_rc efs_lease_read(efs *f,uint64_t serial,uint64_t pos,void *out,size_t n,size_t *got) {
    const unsigned i=file_lease_slot(f,serial);
    if(i==EFS_FILE_LEASES) { if(got) *got=0; return EFS_STALE; }
    return read_object(f,0,f->lease_runs,&f->files_held[i].object,pos,out,n,got);
}
efs_rc efs_lease_stat(const efs *f,uint64_t serial,efs_info *info) {
    if(!info) return EFS_STATE;
    *info=(efs_info){0};
    const unsigned i=file_lease_slot(f,serial);
    if(i==EFS_FILE_LEASES) return EFS_STALE;
    const efs_file_lease *held=&f->files_held[i];
    const efs_object *o=&held->object;
    *info=(efs_info){o->size,o->kind,o->created,o->modified,held->times};
    return EFS_OK;
}
efs_rc efs_lease_retain(efs *f,uint64_t serial) {
    const unsigned i=file_lease_slot(f,serial);
    if(i==EFS_FILE_LEASES) return EFS_STALE;
    if(f->files_held[i].references==UINT32_MAX) return EFS_LIMIT;
    ++f->files_held[i].references;
    return EFS_OK;
}
efs_rc efs_lease_close(efs *f,uint64_t serial) {
    if(f->ready && f->leased.gen && f->snapshot_serial==serial) {
        clear_lease_view(f);
        f->snapshot_serial=0;
        return EFS_OK;
    }
    const unsigned i=file_lease_slot(f,serial);
    if(i==EFS_FILE_LEASES) return EFS_STALE;
    efs_file_lease *held=&f->files_held[i];
    if(!--held->references && held->object.nr) {
        const unsigned first=held->object.first, nr=held->object.nr, after=first+nr;
        move(f->lease_runs+first,f->lease_runs+after,(f->nlease_runs-after)*sizeof(efs_run));
        f->nlease_runs-=nr;
        for(unsigned j=0;j<EFS_FILE_LEASES;j++) {
            efs_file_lease *other=&f->files_held[j];
            if(other->references && other->object.nr && other->object.first>=after)
                other->object.first-=nr;
        }
    }
    return EFS_OK;
}
#ifndef EIDOLON_BOOTFS
efs_rc efs_snapshot_open(efs *f,const char *path,uint64_t *serial) {
    efs_rc rc=path_check(f,0,path);
    if(rc) return rc;
    if(!serial || f->editing || f->leased.gen) return EFS_STATE;
    if(f->lease_serial==UINT64_MAX) return EFS_LIMIT;
    const efs_root *root=&f->cur;
    if(path[1]) {
        const efs_object *o=lookup(root,path);
        if(!o) return EFS_MISSING;
        if(o->kind!=EFS_DIR) return EFS_KIND;
    }
    /* Keep all bindings to check name kind and alias count, but retain
       payload extents only for files this snapshot can actually read. The
       header keeps the full counts; decoding filters again. */
    move(&f->leased,root,sizeof(f->leased));
    move(f->lease_scope,path,pathlen(path)+1);
    efs_root *held=&f->slot;
    copy_root(held,root);
    filter_snapshot(f,held,f->lease_scope);
    f->slot_holds=EFS_SLOT_LEASED;
    zero(f->lease_map,map_words(f)*sizeof(uint64_t));
    mark_in(f,f->lease_map,held,1);
    f->nlease_oids=sort_unique(f->lease_oids,add_oids(f->lease_oids,0,held));
    f->snapshot_serial=*serial=++f->lease_serial;
    return EFS_OK;
}
efs_rc efs_snapshot_stat(const efs *f,uint64_t serial,const char *path,efs_info *out) {
    if(!out) return EFS_STATE;
    *out=(efs_info){0};
    if(!f->ready || !f->leased.gen || f->snapshot_serial!=serial || !f->lease_scope[0]) return EFS_STALE;
    if(!pathlen(path) || !within(f->lease_scope,path)) return EFS_PATH_ERROR;
    const efs_root *r=full((efs *)f,EFS_SLOT_LEASED); /* the slot is a cache */
    if(!r) return EFS_IO;
    if(!path[1]) { *out=(efs_info){0,EFS_DIR,0,0,r->times}; return EFS_OK; }
    const efs_object *o=lookup(r,path);
    if(!o) return EFS_MISSING;
    if(o->kind==EFS_FILE && binding_count(r,o->id)!=1) return EFS_DENIED;
    *out=(efs_info){o->size,o->kind,o->created,o->modified,r->times};
    return EFS_OK;
}
efs_rc efs_snapshot_read(efs *f,uint64_t serial,const char *path,uint64_t pos,
                         void *out,size_t n,size_t *got) {
    if(!got || (!out && n)) return EFS_STATE;
    *got=0;
    efs_info info;
    efs_rc rc=efs_snapshot_stat(f,serial,path,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE) return EFS_KIND;
    const efs_root *r=full(f,EFS_SLOT_LEASED);
    if(!r) return EFS_IO;
    return read_object(f,0,r->runs,lookup(r,path),pos,out,n,got);
}
#endif
/* Pages a draft limited to 'limit' can still stage, counting those of the
   object it replaces (0: none) as free. */
static unsigned draft_room(const efs *f,uint64_t replaced,unsigned limit) {
    unsigned used=0;
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
        if(f->dirty[i].used && f->dirty[i].object!=replaced) ++used;
    return used<limit?limit-used:0;
}
static efs_rc write_object(efs *f,efs_object *a,uint64_t pos,const void *in,size_t n) {
    efs_root *r=&f->overlay;
    efs_rc rc=EFS_OK;
    if(a->kind!=EFS_FILE) return EFS_KIND;
    if(f->stream.state && a->id==f->stream.object) return EFS_STATE;
    if(!n) return EFS_OK;
    if(!in) return EFS_STATE;
    if(pos>=LIMIT_SIZE || n>LIMIT_SIZE-pos) return diagnostic(f,EFS_LIMIT,EFS_DIAG_SIZE,n,LIMIT_SIZE);
    uint32_t first=(uint32_t)(pos/EFS_BLOCK), last=(uint32_t)((pos+n-1)/EFS_BLOCK);
    unsigned need=0;
    if(last-first>=EFS_RAM_PAGES)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_DRAFT,(uint64_t)last-first+1,EFS_RAM_PAGES);
    const unsigned have=draft_room(f,0,EFS_RAM_PAGES);
    for(uint32_t page=first;page<=last;page++) if(!dirty_at(f,a->id,page)) need++;
    if(need>have) return diagnostic(f,EFS_LIMIT,EFS_DIAG_DRAFT,need,have);
    /* Stage read-before-write pages first, without changing the file on failure. */
    efs_dirty *pages[EFS_RAM_PAGES], *fresh[EFS_RAM_PAGES];
    unsigned k=0;
    for(uint32_t page=first;page<=last;page++) {
        efs_dirty *d=dirty_at(f,a->id,page);
        if(!d) {
            unsigned i=0;
            while(i<EFS_DIRTY_PAGES && f->dirty[i].used) ++i;
            if(i==EFS_DIRTY_PAGES) { rc=EFS_LIMIT; break; }
            d=&f->dirty[i];
            uint64_t start=(uint64_t)page*EFS_BLOCK;
            if(pos>start || pos+n<start+EFS_BLOCK) {
                if(!read_page(f,r->runs,a,page,f->pages[d-f->dirty])) { rc=EFS_IO; break; }
                unsigned tail=(unsigned)(a->size%EFS_BLOCK);
                if(tail && page==a->size/EFS_BLOCK) zero(f->pages[d-f->dirty]+tail,EFS_BLOCK-tail);
            }
            d->object=a->id; d->page=page; d->used=1; fresh[k++]=d;
        }
        pages[page-first]=d;
    }
    if(rc) { while(k) fresh[--k]->used=0; return rc; }
    if(a->size<pos+n) a->size=pos+n;
    const uint8_t *s=in;
    while(n) {
        unsigned off=(unsigned)(pos%EFS_BLOCK),take=EFS_BLOCK-off;
        if(take>n) take=(unsigned)n;
        move(f->pages[pages[pos/EFS_BLOCK-first]-f->dirty]+off,s,take);
        pos+=take; n-=take; s+=take;
    }
    f->touched=1; return EFS_OK;
}
efs_rc efs_write(efs *f,const char *path,uint64_t pos,const void *in,size_t n) {
    efs_rc rc=path_check(f,1,path);
    if(rc) return rc;
    unsigned at=object_slot(&f->overlay,binding_lookup(&f->overlay,path));
    return at==EFS_ENTRIES?EFS_MISSING:write_object(f,&f->overlay.objects[at],pos,in,n);
}
#ifndef EIDOLON_BOOTFS
/* Only a trusted resident's root draft may use object targets. A path-scoped
   draft must never gain an escape hatch merely by obtaining an object ID. */
static efs_rc editable_target(efs *f,const efs_target *target,efs_object **out) {
    if(!f->editing || f->scope[0]!='/' || f->scope[1]) return EFS_DENIED;
    const efs_root *live;
    const efs_object *original;
    efs_rc rc=target_object(f,target,&live,&original);
    if(rc) return rc;
    unsigned at=object_slot(&f->overlay,original->id);
    if(at==EFS_ENTRIES) return EFS_STALE;
    efs_object *a=&f->overlay.objects[at];
    if(a->kind!=EFS_FILE || !same(a->oid.bytes,target->object.bytes,sizeof(a->oid.bytes)))
        return EFS_STALE;
    if(f->stream.state && a->id==f->stream.object) return EFS_STATE;
    *out=a;
    return EFS_OK;
}
efs_rc efs_target_write(efs *f,const efs_target *target,uint64_t pos,const void *data,size_t n) {
    efs_object *a;
    efs_rc rc=editable_target(f,target,&a);
    return rc?rc:write_object(f,a,pos,data,n);
}
#endif
static efs_rc editable(efs *f,const char *path,efs_object **item) {
    efs_rc rc=path_check(f,1,path);
    if(rc) return rc;
    efs_root *r=&f->overlay;
    unsigned at=object_slot(r,binding_lookup(r,path));
    if(at==EFS_ENTRIES) return EFS_MISSING;
    efs_object *a=&r->objects[at];
    if(a->kind!=EFS_FILE) return EFS_KIND;
    if(f->stream.state && a->id==f->stream.object) return EFS_STATE;
    *item=a; return EFS_OK;
}
/* limit: EFS_RAM_PAGES, or EFS_DIRTY_PAGES to use the reserve as well. */
static efs_rc replace_object(efs *f,efs_object *a,const void *data,size_t n,unsigned limit) {
    if(!data && n) return EFS_STATE;
    if(n>(size_t)EFS_RAM_PAGES*EFS_BLOCK)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_DRAFT,1+(n-1)/EFS_BLOCK,EFS_RAM_PAGES);
    const unsigned available=draft_room(f,a->id,limit);
    uint64_t need=page_count(n);
    if(need>available) return diagnostic(f,EFS_LIMIT,EFS_DIAG_DRAFT,need,available);
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
        if(f->dirty[i].used && f->dirty[i].object==a->id) f->dirty[i].used=0;
    a->nr=0; a->size=n;
    unsigned seen=0;
    while(seen<f->nreplaced && f->replaced[seen]!=a->id) ++seen;
    if(seen==f->nreplaced) {
        /* Forget objects the draft has since deleted. What is left names
           live objects only, and there are never more than EFS_ENTRIES of
           those, so the list cannot overflow. */
        if(f->nreplaced==EFS_ENTRIES) {
            unsigned kept=0;
            for(unsigned i=0;i<f->nreplaced;i++)
                if(object_slot(&f->overlay,f->replaced[i])<EFS_ENTRIES) f->replaced[kept++]=f->replaced[i];
            f->nreplaced=kept;
        }
        f->replaced[f->nreplaced++]=a->id;
    }
    const uint8_t *p=data;
    /* 'available' above counted enough free pages; still stop at the end. */
    for(unsigned i=0,j=0;n && i<EFS_DIRTY_PAGES;i++) if(!f->dirty[i].used) {
        size_t take=n<EFS_BLOCK?n:EFS_BLOCK;
        f->dirty[i].used=1; f->dirty[i].page=j++;
        f->dirty[i].object=a->id;
        move(f->pages[i],p,take);
        if(take<EFS_BLOCK) zero(f->pages[i]+take,EFS_BLOCK-take);
        n-=take; p+=take;
    }
    if(n) return EFS_STATE;
    f->touched=1; return EFS_OK;
}
efs_rc efs_replace(efs *f,const char *path,const void *data,size_t n) {
    efs_object *a;
    efs_rc rc=editable(f,path,&a);
    return rc?rc:replace_object(f,a,data,n,EFS_RAM_PAGES);
}
#ifndef EIDOLON_BOOTFS
efs_rc efs_target_replace(efs *f,const efs_target *target,const void *data,size_t n) {
    efs_object *a;
    efs_rc rc=editable_target(f,target,&a);
    return rc?rc:replace_object(f,a,data,n,EFS_RAM_PAGES);
}
efs_rc efs_replace_reserved(efs *f,const char *path,const void *data,size_t n) {
    efs_object *a;
    efs_rc rc=editable(f,path,&a);
    return rc?rc:replace_object(f,a,data,n,EFS_DIRTY_PAGES);
}
#endif
efs_rc efs_resize(efs *f,const char *path,uint64_t size) {
    efs_object *a;
    efs_rc rc=editable(f,path,&a);
    if(rc) return rc;
    if(size>LIMIT_SIZE) return diagnostic(f,EFS_LIMIT,EFS_DIAG_SIZE,size,LIMIT_SIZE);
    if(size==a->size) return EFS_OK;
    if(size<a->size) {
        uint32_t page=(uint32_t)(size/EFS_BLOCK);
        unsigned tail=(unsigned)(size%EFS_BLOCK);
        if(tail) {
            efs_dirty *d=dirty_at(f,a->id,page);
            if(!d && mapped(&f->overlay,a,page)) {
                size_t got; uint8_t byte;
                rc=efs_read(f,1,path,size-1,&byte,1,&got);
                if(rc || !got) return rc?rc:EFS_STATE;
                rc=efs_write(f,path,size-1,&byte,1);
                if(rc) return rc;
                d=dirty_at(f,a->id,page);
            }
            if(d) zero(f->pages[d-f->dirty]+tail,EFS_BLOCK-tail);
        }
        uint64_t end=page_count(size);
        for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
            if(f->dirty[i].used && f->dirty[i].page>=end && f->dirty[i].object==a->id)
                f->dirty[i].used=0;
        for(unsigned i=0;i<a->nr;i++) {
            efs_run *x=&f->overlay.runs[a->first+i];
            if(x->logical>=end) { a->nr=i; break; }
            if((uint64_t)x->logical+x->count>end) {
                x->count=(uint32_t)(end-x->logical); a->nr=i+1; break;
            }
        }
    }
    a->size=size; f->touched=1; return EFS_OK;
}
static void mark_runs(efs *f,uint64_t *map,const efs_run *runs,unsigned nr) {
    for(unsigned i=0;i<nr;i++)
        if(runs[i].physical<f->dev.blocks)
            mark(map,runs[i].physical,
                 runs[i].count<f->dev.blocks-runs[i].physical?runs[i].count:f->dev.blocks-runs[i].physical);
}
static void mark_in(efs *f,uint64_t *map,const efs_root *r,int metadata) {
    if(!r->gen) return;
    mark_runs(f,map,r->runs,r->nrun);
    if(!metadata) return;
    for(unsigned t=0;t<EFS_TREES;t++) {
        for(unsigned i=0;i<r->layout.nindex[t];i++)
            if(r->layout.index[t][i].block<f->dev.blocks) mark(map,r->layout.index[t][i].block,1);
        for(unsigned i=0;i<r->layout.nleaf[t];i++) {
            const uint64_t block=r->layout.leaf[leaf_base[t]+i].block;
            if(block<f->dev.blocks) mark(map,block,1);
        }
    }
}
/* Blocks that file data leaves for metadata (see EFS_META_RESERVE). */
static uint64_t meta_reserve(const efs *f) {
    const uint64_t area=f->data_end-EFS_FIRST_DATA;
    uint64_t n=area/8;
    if(n<2*EFS_COMMIT_METADATA) n=2*EFS_COMMIT_METADATA;
    if(n>EFS_META_RESERVE) n=EFS_META_RESERVE;
    return n<area/2?n:area/2;
}
/* Free blocks in the occupancy map. */
static uint64_t free_count(const efs *f) {
    uint64_t n=0;
    for(uint64_t b=EFS_FIRST_DATA;b<f->data_end;) {
        if(!(b%64) && f->data_end-b>=64) { n+=64-(uint64_t)__builtin_popcountll(f->occupied[b/64]); b+=64; continue; }
        n+=!marked(f->occupied,b); ++b;
    }
    return n;
}
/* Every block a retained tree, pin, lease or stream still owns. The
   snapshot keeps its metadata and the payload of the files it can read. */
static efs_rc occupancy(efs *f) {
    efs_rc rc=refresh_pins(f);
    if(rc) return rc;
    clear_map(f->occupied,f->dev.blocks);
    mark(f->occupied,0,EFS_FIRST_DATA);
    if(f->data_end<f->dev.blocks) mark(f->occupied,f->data_end,f->dev.blocks-f->data_end);
    mark_in(f,f->occupied,&f->cur,1);
    const unsigned words=map_words(f);
    for(unsigned i=0;i<words;i++)
        f->occupied[i]|=(f->prev.gen?f->prev_map[i]:0)|f->pins_map[i]|(f->leased.gen?f->lease_map[i]:0);
    mark_runs(f,f->occupied,f->lease_runs,f->nlease_runs);
    if(f->stream.state==2) mark(f->occupied,f->stream.base,page_count(f->stream.size));
    return EFS_OK;
}
static efs_rc unknown(efs *f,efs_rc ret,enum efs_reason stage) {
    diagnostic(f,ret,stage,0,0);
    f->diag.must_remount=1; f->diag.draft_retained=0;
    f->ready=0; invalidate_leases(f); efs_discard(f); return ret;
}
static efs_rc stream_object(efs *f,const efs_object *a,uint64_t size) {
    if(f->stream.state || !f->dev.write || !f->dev.flush) return EFS_STATE;
    if(!size || size>EFS_STREAM_MAX)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_SIZE,size,EFS_STREAM_MAX);
    uint64_t need=page_count(size),max=0,run=0,last=f->data_end;
    if(occupancy(f)) return EFS_IO;
    if(free_count(f)<need+meta_reserve(f))
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,need+meta_reserve(f),free_count(f));
    for(uint64_t p=EFS_FIRST_DATA;p<last;p++) {
        if(marked(f->occupied,p)) { run=0; continue; }
        if(++run>max) max=run;
        if(run==need) {
            f->stream.state=1; f->stream.base=p+1-need; f->stream.size=size; f->stream.written=0;
            f->stream.object=a->id; return EFS_OK;
        }
    }
    return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,need,max);
}
efs_rc efs_stream_begin(efs *f,const char *path,uint64_t size) {
    efs_object *a;
    efs_rc rc=editable(f,path,&a);
    return rc?rc:stream_object(f,a,size);
}
#ifndef EIDOLON_BOOTFS
efs_rc efs_target_stream_begin(efs *f,const efs_target *target,uint64_t size) {
    efs_object *a;
    efs_rc rc=editable_target(f,target,&a);
    return rc?rc:stream_object(f,a,size);
}
#endif
efs_rc efs_stream_push(efs *f,const void *data,size_t n) {
    if(!f->ready || !f->editing || f->stream.state!=1 || (!data && n)) return EFS_STATE;
    if(n>f->stream.size-f->stream.written)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_SIZE,n,f->stream.size-f->stream.written);
    const uint8_t *p=data;
    while(n) {
        uint64_t at=f->stream.written;
        unsigned offset=(unsigned)(at%EFS_BLOCK), take=EFS_BLOCK-offset;
        if(take>n) take=(unsigned)n;
        move(f->stream_page+offset,p,take);
        f->stream.written+=take;
        if(offset+take==EFS_BLOCK || f->stream.written==f->stream.size) {
            if(offset+take<EFS_BLOCK) zero(f->stream_page+offset+take,EFS_BLOCK-offset-take);
            if(!f->dev.write(f->dev.ctx,f->stream.base+at/EFS_BLOCK,f->stream_page))
                return unknown(f,EFS_IO,EFS_DIAG_STAGE_IO);
        }
        p+=take; n-=take;
    }
    return EFS_OK;
}
efs_rc efs_stream_finish(efs *f) {
    if(!f->ready || !f->editing || f->stream.state!=1 || f->stream.written!=f->stream.size)
        return EFS_STATE;
    efs_root *r=&f->overlay;
    unsigned at=object_slot(r,f->stream.object);
    if(at==EFS_ENTRIES) return EFS_STATE;
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
        if(f->dirty[i].used && f->stream.object==f->dirty[i].object) f->dirty[i].used=0;
    r->objects[at].size=f->stream.size; r->objects[at].nr=0;
    f->stream.state=2; f->touched=1;
    return EFS_OK;
}
/* Draw the first free block at or after p from the occupancy map. */
static uint64_t allocate(efs *f,uint64_t p) {
    for(uint64_t last=f->data_end;p<last;) {
        if(!(p%64) && f->occupied[p/64]==UINT64_MAX) { p+=64; continue; }
        if(!marked(f->occupied,p)) { mark(f->occupied,p,1); return p; }
        ++p;
    }
    return 0;
}
int efs_has_free_data_blocks(efs *f,unsigned count) {
    if(!f->ready || f->editing || !f->dev.write || !f->dev.flush || occupancy(f)) return 0;
    return free_count(f)>=(uint64_t)count+meta_reserve(f);
}
static int append(efs_root *r,unsigned first,efs_run x) {
    if(r->nrun>first) {
        efs_run *prev=&r->runs[r->nrun-1];
        if((uint64_t)prev->logical+prev->count==x.logical &&
           prev->physical+prev->count==x.physical) {
            prev->count+=x.count; return 1;
        }
    }
    if(r->nrun>=EFS_EXTENTS) return 0;
    r->runs[r->nrun++]=x; return 1;
}
static int remap(efs_root *r,efs_object *out,const efs_object *a,const efs *f,
                 const unsigned *ordered,const uint64_t *phys,unsigned n) {
    unsigned first=r->nrun, i=0, j=0;
    out->first=first;
    efs_run old={0,0,0};
    while(i<n || old.count || j<a->nr) {
        if(!old.count && j<a->nr) old=f->overlay.runs[a->first+j++];
        if(i==n) {
            if(!append(r,first,old)) return 0;
            old.count=0;
            continue;
        }
        uint32_t page=f->dirty[ordered[i]].page;
        if(old.count && page>=old.logical && page-old.logical>=old.count) {
            if(!append(r,first,old)) return 0;
            old.count=0;
            continue;
        }
        if(old.count && page>=old.logical) {
            uint32_t prefix=page-old.logical;
            if(prefix && !append(r,first,(efs_run){old.logical,prefix,old.physical})) return 0;
            old.logical+=prefix+1; old.physical+=prefix+1; old.count-=prefix+1;
        }
        if(!append(r,first,(efs_run){page,1,phys[i++]})) return 0;
    }
    out->nr=r->nrun-first; return 1;
}
/* Planning marks pointers to blocks not yet written. */
#define FRESH 0x80000000u
static unsigned tree_count(const efs_root *r,unsigned t) {
    return t==0?r->n:t==1?r->nobj:r->nrun;
}
/* Runs are laid out in object order: find the object that owns run k. */
static const efs_object *run_owner(const efs_root *r,unsigned k) {
    unsigned lo=0,hi=r->nobj;
    while(lo<hi) {
        unsigned m=lo+(hi-lo)/2;
        if(r->objects[m].first<=k) lo=m+1; else hi=m;
    }
    while(lo && (!r->objects[lo-1].nr || k>=r->objects[lo-1].first+r->objects[lo-1].nr)) --lo;
    return lo?&r->objects[lo-1]:0;
}
static void encode_record(const efs_root *r,unsigned t,unsigned k,uint8_t *out) {
    zero(out,record_size[t]);
    if(t==0) {
        const efs_binding *b=&r->bindings[k];
        move(out,b->path,EFS_PATH); put(out+EFS_PATH,8,b->object); put(out+EFS_PATH+8,8,b->parent);
    } else if(t==1) {
        const efs_object *a=&r->objects[k];
        put(out,8,a->id);
        if(r->namespace_mode==EFS_NS_RANDOM128) move(out+8,a->oid.bytes,16);
        put(out+24,8,a->size); put(out+32,4,a->kind); put(out+36,4,a->nr);
        if(r->times) { put(out+40,8,a->created); put(out+48,8,a->modified); }
    } else {
        const efs_object *a=run_owner(r,k);
        const efs_run *x=&r->runs[k];
        put(out,8,a?a->id:0); put(out+8,4,x->logical); put(out+12,4,x->count); put(out+16,8,x->physical);
    }
}
static int key_cmp(const efs_root *a,unsigned t,unsigned i,const efs_root *b,unsigned j) {
    if(t==0) return order(a->bindings[i].path,b->bindings[j].path);
    uint64_t x,y;
    if(t==1) { x=a->objects[i].id; y=b->objects[j].id; }
    else {
        const efs_object *p=run_owner(a,i),*q=run_owner(b,j);
        x=p?p->id:0; y=q?q->id:0;
        if(x==y) { x=a->runs[i].logical; y=b->runs[j].logical; }
    }
    return x<y?-1:x>y;
}
static int records_equal(const efs_root *a,unsigned t,unsigned i,const efs_root *b,unsigned j,unsigned n) {
    uint8_t x[BIND_RECORD],y[BIND_RECORD];
    for(unsigned k=0;k<n;k++) {
        encode_record(a,t,i+k,x); encode_record(b,t,j+k,y);
        if(!same(x,y,record_size[t])) return 0;
    }
    return 1;
}
/* Split n items into the fewest groups of at most cap, evenly. */
static unsigned groups(unsigned n,unsigned cap) { return (n+cap-1)/cap; }
static unsigned group_size(unsigned n,unsigned k,unsigned i) { return n/k+(i<n%k); }
static unsigned emit_leaves(efs_root *r,unsigned t,unsigned m,int store) {
    const unsigned k=groups(m,per_leaf[t]);
    if(store) for(unsigned i=0;i<k;i++)
        r->layout.leaf[leaf_base[t]+r->layout.nleaf[t]++]=(efs_ptr){0,0,group_size(m,k,i)|FRESH};
    return k;
}
/* Align the new records with the old root's leaves by key: an old leaf
   whose key range now holds exactly the same records is kept. */
static unsigned leaf_pass(efs_root *r,const efs_root *o,unsigned t,int store,uint64_t zone) {
    const unsigned total=tree_count(r,t);
    unsigned out=0,j=0;
    if(o) for(unsigned i=0,start=0,nold=o->layout.nleaf[t];i<nold;i++) {
        const efs_ptr *old=&o->layout.leaf[leaf_base[t]+i];
        const unsigned next=start+old->count;
        unsigned m=0;
        if(i+1<nold) while(j+m<total && key_cmp(r,t,j+m,o,next)<0) ++m;
        else m=total-j;
        if(m==old->count && old->block<zone && records_equal(r,t,j,o,start,m)) {
            if(store) r->layout.leaf[leaf_base[t]+r->layout.nleaf[t]++]=*old;
            ++out;
        } else if(m) out+=emit_leaves(r,t,m,store);
        j+=m; start=next;
    }
    if(j<total) out+=emit_leaves(r,t,total-j,store);
    return out;
}
static unsigned emit_index(efs_root *r,unsigned t,unsigned first,unsigned m,int store) {
    const unsigned k=groups(m,EFS_PTR_PER_INDEX);
    for(unsigned i=0;store && i<k;i++) {
        const unsigned size=group_size(m,k,i);
        uint32_t records=0;
        for(unsigned c=0;c<size;c++) records+=r->layout.leaf[leaf_base[t]+first+c].count&~FRESH;
        r->layout.index[t][r->layout.nindex[t]++]=(efs_ptr){0,0,records|FRESH};
        first+=size;
    }
    return k;
}
static unsigned index_pass(efs_root *r,const efs_root *o,unsigned t,int store,uint64_t zone) {
    const unsigned nleaf=r->layout.nleaf[t];
    unsigned out=0,j=0,record=0;
    if(o) for(unsigned b=0,oleaf=0,orec=0,nold=o->layout.nindex[t];b<nold;b++) {
        /* The old index block's children and the record after them. */
        unsigned kids=0,sum=0;
        while(sum<o->layout.index[t][b].count) sum+=o->layout.leaf[leaf_base[t]+oleaf+kids++].count;
        const unsigned next=orec+sum;
        unsigned m=0,r0=record;
        if(b+1<nold) while(j+m<nleaf && key_cmp(r,t,r0,o,next)<0) {
            r0+=r->layout.leaf[leaf_base[t]+j+m].count&~FRESH; ++m;
        } else {
            m=nleaf-j;
            for(unsigned c=0;c<m;c++) r0+=r->layout.leaf[leaf_base[t]+j+c].count&~FRESH;
        }
        int kept=m==kids && o->layout.index[t][b].block<zone;
        for(unsigned c=0;kept && c<m;c++) {
            const efs_ptr *x=&r->layout.leaf[leaf_base[t]+j+c],*y=&o->layout.leaf[leaf_base[t]+oleaf+c];
            kept=x->block==y->block && x->crc==y->crc && x->count==y->count;
        }
        if(kept) {
            if(store) r->layout.index[t][r->layout.nindex[t]++]=o->layout.index[t][b];
            ++out;
        } else if(m) out+=emit_index(r,t,j,m,store);
        j+=m; record=r0; oleaf+=kids; orec=next;
    }
    if(j<nleaf) out+=emit_index(r,t,j,nleaf-j,store);
    return out;
}
/* Lay out one tree against the old root's; return 0 if it cannot fit.
   Blocks at or above zone are never kept (see crash_zone). */
static int plan_tree(efs_root *r,const efs_root *o,unsigned t,uint64_t zone) {
    const unsigned total=tree_count(r,t);
    const unsigned limit=2*groups(total,per_leaf[t])+2;
    unsigned out=o?leaf_pass(r,o,t,0,zone):limit+1;
    const efs_root *align=out<=limit && out<=leaf_room[t]?o:0;
    r->layout.nleaf[t]=0;
    leaf_pass(r,align,t,1,zone);
    if(r->layout.nleaf[t]>leaf_room[t]) return 0;
    const unsigned ilimit=2*groups(r->layout.nleaf[t],EFS_PTR_PER_INDEX)+2;
    out=align?index_pass(r,align,t,0,zone):ilimit+1;
    r->layout.nindex[t]=0;
    index_pass(r,out<=ilimit && out<=EFS_INDEX_MAX?align:0,t,1,zone);
    return r->layout.nindex[t]<=EFS_INDEX_MAX;
}
/* Where a crash area would go while none is reserved. Metadata kept there
   would block enabling it for as long as the tree went unchanged, so new
   metadata avoids it and old metadata there is rewritten elsewhere. */
static uint64_t crash_zone(const efs *f) {
    if(f->crash_reserved || f->data_end<=EFS_FIRST_DATA+EFS_CRASH_BLOCKS+1) return UINT64_MAX;
    return f->data_end-EFS_CRASH_BLOCKS;
}
/* Give every fresh pointer a block, below the zone where possible. No
   disk writes. */
static unsigned allocate_tree(efs *f,efs_root *r,uint64_t zone) {
    f->nfresh=0;
    uint64_t low=EFS_FIRST_DATA,high=zone;
    for(unsigned t=0;t<EFS_TREES;t++) {
        efs_ptr *lists[2]={&r->layout.leaf[leaf_base[t]],r->layout.index[t]};
        const unsigned counts[2]={r->layout.nleaf[t],r->layout.nindex[t]};
        for(unsigned l=0;l<2;l++) for(unsigned i=0;i<counts[l];i++) if(lists[l][i].count&FRESH) {
            uint64_t block=low<zone?allocate(f,low):0;
            if(block>=zone) { block=0; low=zone; }
            if(block) low=block+1;
            else if(zone<f->data_end && (block=allocate(f,high))) high=block+1;
            if(!block) return 0;
            lists[l][i].block=block;
            f->fresh[f->nfresh++]=block;
        }
    }
    return 1;
}
static void encode_root(const efs_root *r,uint8_t *b) {
    zero(b,EFS_BLOCK); move(b,"EFSROOT3",8);
    put(b+8,8,r->gen); put(b+16,4,r->n); put(b+20,4,r->nobj); put(b+24,4,r->nrun);
    const unsigned flags=(r->times?ROOT_TIMES:0) |
                         ((r->incompat&EFS_FEATURE_LINEAGE)?ROOT_LINEAGE:0) |
                         (r->history.actor?ROOT_HISTORY:0);
    put(b+28,4,r->namespace_mode|flags);
    put(b+R_NEXT,8,r->next_object);
    if(r->namespace_mode==EFS_NS_RANDOM128) move(b+R_ROOT_OID,r->root_oid.bytes,16);
    if(r->times) put(b+R_PUBLISHED,8,r->published);
    if(flags&ROOT_LINEAGE) {
        move(b+R_LINEAGE,r->lineage,sizeof(r->lineage));
        put(b+R_LINEAGE_SINCE,8,r->lineage_since);
    }
    if(flags&ROOT_HISTORY) {
        put(b+R_HISTORY,8,r->history.predecessor);
        put(b+R_ACTOR,4,r->history.actor);
        move(b+R_NAME,r->history.name,sizeof(r->history.name));
    }
    for(unsigned t=0,at=0;t<EFS_TREES;t++) {
        put(b+R_COUNTS+4*t,4,r->layout.nindex[t]);
        for(unsigned i=0;i<r->layout.nindex[t];i++,at++) encode_ptr(b+R_PTRS+16*at,&r->layout.index[t][i]);
    }
    seal(b);
}
static void block_header(uint8_t *b,const char *magic,uint64_t gen,unsigned count,unsigned tree) {
    zero(b,EFS_BLOCK); move(b,magic,8);
    put(b+8,8,gen); put(b+16,4,count); put(b+20,4,tree);
}
/* Write the fresh leaves and index blocks of every tree, then the root. */
static int store_tree(efs *f,efs_root *r,uint64_t base) {
    uint8_t *b=f->leaf;
    for(unsigned t=0;t<EFS_TREES;t++) {
        efs_ptr *leaves=&r->layout.leaf[leaf_base[t]];
        for(unsigned i=0,record=0;i<r->layout.nleaf[t];i++) {
            efs_ptr *lp=&leaves[i];
            const unsigned count=lp->count&~FRESH;
            if(lp->count&FRESH) {
                block_header(b,leaf_magic[t],r->gen,count,t);
                for(unsigned k=0;k<count;k++) encode_record(r,t,record+k,b+HDR+record_size[t]*k);
                seal(b);
                lp->crc=(uint32_t)get(b+CRC_AT,4); lp->count=count;
                if(!f->dev.write(f->dev.ctx,lp->block,b)) return 0;
            }
            record+=count;
        }
        for(unsigned i=0,leaf=0;i<r->layout.nindex[t];i++) {
            efs_ptr *ip=&r->layout.index[t][i];
            const unsigned records=ip->count&~FRESH;
            unsigned kids=0,sum=0;
            while(sum<records) sum+=leaves[leaf+kids++].count;
            if(ip->count&FRESH) {
                block_header(b,"EFSINDX3",r->gen,kids,t);
                for(unsigned k=0;k<kids;k++) encode_ptr(b+HDR+PTR_RECORD*k,&leaves[leaf+k]);
                seal(b);
                ip->crc=(uint32_t)get(b+CRC_AT,4); ip->count=records;
                if(!f->dev.write(f->dev.ctx,ip->block,b)) return 0;
            }
            leaf+=kids;
        }
    }
    encode_root(r,f->buf);
    return f->dev.write(f->dev.ctx,base,f->buf);
}
static void encode_pin(efs *f,unsigned slot,const efs_pin *p,const char *magic) {
    uint8_t *b=f->buf;
    zero(b,EFS_BLOCK); move(b,magic,8);
    put(b+8,4,slot); put(b+12,4,p->managed); put(b+16,8,p->gen); put(b+24,8,pin_base(f,slot)+2);
    move(b+32,p->uuid,16); move(b+48,p->digest,32); seal(b);
}
static int persist_pin(efs *f,unsigned slot,unsigned copy,const efs_pin *p,int kind) {
    efs_pin check;
    encode_pin(f,slot,p,kind==PIN_SET?"EFSPIN03":"EFSFREE3");
    return f->dev.write(f->dev.ctx,pin_base(f,slot)+copy,f->buf) &&
           f->dev.flush(f->dev.ctx) &&
           load_pin_record(f,slot,copy,&check)==kind && same_descriptor(&check,p);
}
static int mirror_matches(efs *f,unsigned slot,unsigned copy,const efs_pin *p,int kind) {
    efs_pin found;
    return load_pin_record(f,slot,copy,&found)==kind && same_descriptor(&found,p);
}
static efs_rc retire_pin(efs *f,const efs_pin *p,const efs_pin *keep,size_t count) {
    if(!f->ready || !p || !p->gen || count>2*EFS_PIN_COUNT ||
       (count && !keep)) return EFS_STATE;
    if(!(f->cur.incompat&EFS_FEATURE_RECYCLE)) return EFS_UNSUPPORTED;
    if(!f->dev.write || !f->dev.flush) return EFS_STATE;
    for(size_t i=0;i<count;i++)
        if(p->gen==keep[i].gen && same(p->uuid,keep[i].uuid,16)) return EFS_DENIED;
    if(p->gen==f->cur.gen || p->gen==f->prev.gen) return EFS_DENIED;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) {
        if(same_pin(&f->retired[i],p)) return EFS_OK;
        if(!same_pin(&f->pins[i],p)) continue;
        efs_pin target;
        move(&target,&f->pins[i],sizeof(target));
        /* Preserve a known-live mirror until the first tombstone is durable. */
        unsigned first=mirror_matches(f,i,0,&target,PIN_SET)?1:0;
        if(!mirror_matches(f,i,first^1,&target,PIN_SET) ||
           !persist_pin(f,i,first,&target,PIN_RETIRED) ||
           !persist_pin(f,i,first^1,&target,PIN_RETIRED))
            return unknown(f,EFS_IO,EFS_DIAG_PUBLICATION);
        move(&f->retired[i],&target,sizeof(target));
        f->pins[i].gen=f->archived[i].gen=0;
        f->pins_stale=1;
        return EFS_OK;
    }
    return EFS_STALE;
}
efs_rc efs_retire_pin(efs *f,const efs_pin *p,const efs_pin *keep,size_t count) {
    return f->editing?EFS_STATE:retire_pin(f,p,keep,count);
}
/* A pin's digest: the chain over its root header copy and the trees in
   the order load_tree reads them, without decoding the records. */
static efs_rc tree_digest(efs *f,uint64_t base,uint64_t gen,uint64_t last,uint8_t digest[32]) {
    uint8_t *b=f->buf;
    zero(digest,32);
    if(!f->dev.read(f->dev.ctx,base,b)) return EFS_IO;
    if(!checked(b,"EFSROOT3") || get(b+8,8)!=gen) return EFS_FORMAT;
    chain(f,b,digest);
    clear_map(f->seen,last);
    for(unsigned t=0,at=0;t<EFS_TREES;t++) {
        const unsigned n=(unsigned)get(b+R_COUNTS+4*t,4);
        if(n>EFS_INDEX_MAX) return EFS_FORMAT;
        for(unsigned i=0;i<n;i++,at++) {
            efs_ptr ip;
            decode_ptr(&ip,b+R_PTRS+16*at);
            efs_rc rc=child_block(f,&ip,"EFSINDX3",t,gen,last,f->other,digest,0);
            if(rc) return rc;
            const unsigned kids=(unsigned)get(f->other+16,4);
            if(!kids || kids>EFS_PTR_PER_INDEX) return EFS_FORMAT;
            for(unsigned j=0;j<kids;j++) {
                efs_ptr lp;
                decode_ptr(&lp,f->other+HDR+PTR_RECORD*j);
                rc=child_block(f,&lp,leaf_magic[t],t,gen,last,f->leaf,digest,1);
                if(rc) return rc;
            }
        }
    }
    return EFS_OK;
}
static efs_rc pin_current(efs *f,efs_pin *out,efs_prepublished hook,void *arg,unsigned managed) {
    if(!f->ready || !out) return EFS_STATE;
    /* Inside a commit the slot holds the publication; the stale set is a
       superset and has room for one more pin. */
    if(!f->editing) {
        efs_rc rc=refresh_pins(f);
        if(rc) return rc;
    }
    const efs_root *active=&f->cur;
    if(!(active->incompat&EFS_FEATURE_PINS)) return EFS_UNSUPPORTED;
    unsigned free=EFS_PIN_COUNT;
    for(unsigned i=0;i<EFS_PIN_COUNT;i++) {
        if(f->pins[i].gen==active->gen) { move(out,&f->pins[i],sizeof(*out)); return EFS_OK; }
        if(!f->pins[i].gen && free==EFS_PIN_COUNT) free=i;
    }
    if(!f->dev.write || !f->dev.flush) return EFS_STATE;
    if(free==EFS_PIN_COUNT) return diagnostic(f,EFS_LIMIT,EFS_DIAG_PINS,EFS_PIN_COUNT+1,EFS_PIN_COUNT);
    uint64_t at=pin_base(f,free);
    /* On recovery one copy can still be old or torn. Normalize both
       tombstones before touching the archive bank, never overwrite the
       last trustworthy record when repairing. */
    const efs_pin *tombstone=&f->retired[free];
    if(tombstone->gen) {
        for(unsigned i=0;i<2;i++)
            if(!mirror_matches(f,free,i,tombstone,PIN_RETIRED) &&
               (!mirror_matches(f,free,i^1,tombstone,PIN_RETIRED) ||
                !persist_pin(f,free,i,tombstone,PIN_RETIRED)))
                return unknown(f,EFS_IO,EFS_DIAG_PREPARE_IO);
    }
    efs_pin p;
    p.gen=active->gen; p.managed=managed; move(p.uuid,active->id,sizeof(p.uuid));
    /* The archive is a copy of the root header; the trees are shared. */
    encode_root(active,f->buf);
    if(!f->dev.write(f->dev.ctx,at+2,f->buf) || !f->dev.flush(f->dev.ctx) ||
       tree_digest(f,at+2,p.gen,f->data_end,p.digest))
        return unknown(f,EFS_IO,EFS_DIAG_PREPARE_IO);
    if(hook && !hook(arg)) return unknown(f,EFS_STOP,EFS_DIAG_PREPARE_IO);
    for(unsigned i=0;i<2;i++)
        if(!persist_pin(f,free,i,&p,PIN_SET))
            return unknown(f,EFS_IO,EFS_DIAG_PUBLICATION);
    f->retired[free].gen=0;
    move(&f->archived[free],active,sizeof(f->archived[free]));
    if(f->slot_holds==EFS_SLOT_PIN+free) f->slot_holds=EFS_SLOT_NONE;
    add_pin(f,active);
    move(&f->pins[free],&p,sizeof(p)); move(out,&p,sizeof(p));
    return EFS_OK;
}
efs_rc efs_pin_current(efs *f,efs_pin *out,efs_prepublished hook,void *arg) {
    return f->editing?EFS_STATE:pin_current(f,out,hook,arg,0);
}
void efs_track_history(efs *f,int enabled) { f->track_history=enabled!=0; }

int efs_history_enabled(const efs *f) {
    if(!f->ready) return 0;
    const efs_root *root=&f->cur;
    return root->namespace_mode==EFS_NS_RANDOM128 && (root->incompat&EFS_FEATURE_RECYCLE) &&
        (f->track_history || (root->incompat&EFS_FEATURE_HISTORY));
}
int efs_history_read(const efs *f,uint64_t generation,efs_history *out) {
    if(!f->ready || !out) return 0;
    for(unsigned i=0;i<2+EFS_PIN_COUNT;i++) {
        if(i>=2 && !f->pins[i-2].gen) continue;
        const uint64_t gen=!i?f->cur.gen:i==1?f->prev.gen:f->archived[i-2].gen;
        const efs_history *h=!i?&f->cur.history:i==1?&f->prev.history:&f->archived[i-2].history;
        if(gen && h->actor && (!generation || h->predecessor==generation-1)) {
            *out=*h;
            return 1;
        }
        if(!generation) break;
    }
    return 0;
}
efs_rc efs_history_actor(efs *f,unsigned actor,const char *name) {
    if(!f->editing || !efs_history_enabled(f)) return EFS_STATE;
    efs_history record={.actor=actor};
    if(actor==EFS_HISTORY_RESIDENT && name) {
        unsigned i=0;
        for(;i<EFS_HISTORY_NAME && name[i];i++) record.name[i]=name[i];
        if(name[i] || !history_name(record.name)) return EFS_PATH_ERROR;
    } else if(actor!=EFS_HISTORY_CONTROLLER && actor!=EFS_HISTORY_UNDO) return EFS_STATE;
    f->overlay.history=record;
    return EFS_OK;
}
static efs_rc history_pin(efs *f) {
    const uint64_t active=f->cur.gen;
    if(efs_has_pin(f,active)) return EFS_OK;
    if(!efs_pin_available(f)) {
        const efs_pin *old=0;
        const uint64_t alternate=f->prev.gen;
        for(unsigned i=0;i<EFS_PIN_COUNT;i++) {
            const efs_pin *candidate=&f->pins[i];
            if(!candidate->managed || candidate->gen==alternate || candidate->gen==f->restore_source) continue;
            if(!old || candidate->gen<old->gen) old=candidate;
        }
        if(!old) return EFS_LIMIT;
        efs_rc rc=retire_pin(f,old,0,0);
        if(rc) return rc;
    }
    efs_pin pinned;
    return pin_current(f,&pinned,0,0,1);
}

/* Scratch while merging: f->scratch holds the locator each past object
   received; f->seen marks current objects already added (bit i) and current
   objects named outside /work (bit EFS_ENTRIES+i); f->occupied the payload
   blocks taken so far. */
static efs_rc restore_merge(efs *f,const efs_root *current,const efs_root *past) {
    efs_root *out=&f->overlay;
    uint64_t *imported=f->scratch;
    for(unsigned i=0;i<past->nobj;i++) imported[i]=0;
    clear_map(f->seen,2*EFS_ENTRIES);
    for(unsigned i=0;i<current->n;i++) if(!within("/work",current->bindings[i].path)) {
        const unsigned slot=object_slot(current,current->bindings[i].object);
        if(slot==EFS_ENTRIES) return EFS_FORMAT;
        mark(f->seen,EFS_ENTRIES+slot,1);
    }
    clear_map(f->occupied,f->dev.blocks);
    out->n=out->nobj=out->nrun=0;
    for(unsigned a=0,b=0;;) {
        while(a<current->n && within("/work",current->bindings[a].path)) ++a;
        while(b<past->n && !within("/work",past->bindings[b].path)) ++b;
        if(a==current->n && b==past->n) break;
        const int take_past=b<past->n && (a==current->n ||
            order(past->bindings[b].path,current->bindings[a].path)<0);
        const efs_root *src=take_past?past:current;
        const efs_binding *entry=&src->bindings[take_past?b++:a++];
        const unsigned index=object_slot(src,entry->object);
        if(index==EFS_ENTRIES) return EFS_FORMAT;
        efs_object object;
        move(&object,&src->objects[index],sizeof(object));
        int add=0;
        if(take_past && imported[index]) object.id=imported[index];
        else if(take_past) {
            const unsigned live=object_slot(current,object.id);
            if(live==EFS_ENTRIES) {
                if(out->next_object==UINT64_MAX) return EFS_LIMIT;
                object.id=out->next_object++;
                efs_rc rc=new_oid(f,&object.oid,0,0);
                if(rc) return rc;
            } else {
                if(!same(current->objects[live].oid.bytes,object.oid.bytes,16)) return EFS_FORMAT;
                if(marked(f->seen,EFS_ENTRIES+live)) return EFS_DENIED;
            }
            imported[index]=object.id;
            add=1;
        } else if(!marked(f->seen,index)) {
            mark(f->seen,index,1);
            add=1;
        }
        if(add) {
            if(out->nobj==EFS_ENTRIES || object.nr>EFS_EXTENTS-out->nrun) return EFS_LIMIT;
            const unsigned first=object.first;
            object.first=out->nrun;
            for(unsigned i=0;i<object.nr;i++) {
                const efs_run run=src->runs[first+i];
                if(run.physical>=f->dev.blocks || run.count>f->dev.blocks-run.physical ||
                   !claim(f->occupied,run.physical,run.count)) return EFS_DENIED;
                out->runs[out->nrun++]=run;
            }
            move(&out->objects[out->nobj++],&object,sizeof(object));
        }
        if(out->n==EFS_ENTRIES) return EFS_LIMIT;
        fill_binding(&out->bindings[out->n++],entry->path,pathlen(entry->path),0,object.id);
    }
    sort_objects(out->objects,out->nobj);
    for(unsigned i=0;i<out->n;i++) {
        efs_binding *x=&out->bindings[i];
        x->parent=binding_parent(out,x->path,leaf_offset(x->path,pathlen(x->path)));
        if(!x->parent) return EFS_LIMIT;
    }
    return EFS_OK;
}
efs_rc efs_restore_work(efs *f,uint64_t generation) {
    if(!efs_history_enabled(f) || f->editing) return EFS_STATE;
    efs_history target;
    if(!generation || generation>efs_generation(f) || !efs_history_read(f,generation,&target) ||
       !efs_has_pin(f,target.predecessor)) return EFS_STALE;
    const efs_root *past=view(f,0,target.predecessor);
    const efs_root *current=&f->cur;
    if(!past || past->namespace_mode!=EFS_NS_RANDOM128 ||
       !same(past->root_oid.bytes,current->root_oid.bytes,16)) return EFS_DENIED;
    efs_rc rc=efs_begin(f,"/");
    if(rc) return rc;
    rc=restore_merge(f,current,past);
    if(!rc) rc=efs_history_actor(f,EFS_HISTORY_UNDO,0);
    if(!rc) {
        f->restore_source=target.predecessor;
        f->touched=1;
        rc=efs_commit(f,0,0);
    }
    if(f->editing) efs_discard(f);
    return rc;
}

/* Did this draft change the object's contents relative to the committed
   root? A replacement, new pages, a stream, a size change or a truncated
   extent list. */
static int content_changed(const efs *f,const efs_object *a,const efs_root *old,const efs_object *o) {
    if(f->stream.state==2 && f->stream.object==a->id) return 1;
    for(unsigned i=0;i<f->nreplaced;i++) if(f->replaced[i]==a->id) return 1;
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++)
        if(f->dirty[i].used && f->dirty[i].object==a->id) return 1;
    if(a->size!=o->size || a->nr!=o->nr) return 1;
    for(unsigned i=0;i<a->nr;i++) {
        const efs_run *x=&f->overlay.runs[a->first+i],*y=&old->runs[o->first+i];
        if(x->logical!=y->logical || x->count!=y->count || x->physical!=y->physical) return 1;
    }
    return 0;
}
static int work_changed(const efs *f) {
    const efs_root *old=&f->cur, *draft=&f->overlay;
    unsigned a=0,b=0;
    for(;;) {
        while(a<old->n && !within("/work",old->bindings[a].path)) ++a;
        while(b<draft->n && !within("/work",draft->bindings[b].path)) ++b;
        if(a==old->n || b==draft->n) return a!=old->n || b!=draft->n;
        const efs_binding *x=&old->bindings[a++], *y=&draft->bindings[b++];
        if(x->object!=y->object || order(x->path,y->path)) return 1;
        const efs_object *before=lookup(old,x->path), *after=lookup(draft,y->path);
        if(!before || !after || content_changed(f,after,old,before)) return 1;
    }
}
/* One clock reading per publication. Must run before extents are remapped. */
static void stamp(efs *f,efs_root *pending) {
    const efs_root *old=&f->cur;
    const uint64_t now=clock_now(f);
    pending->published=now;
    for(unsigned i=0;i<pending->nobj;i++) {
        efs_object *a=&pending->objects[i];
        const unsigned j=object_slot(old,a->id);
        if(j==EFS_ENTRIES) a->created=a->modified=now;
        else if(content_changed(f,a,old,&old->objects[j])) a->modified=now;
    }
}
static efs_rc commit(efs *f,efs_prepublished before,efs_prepublished hook,void *arg) {
    if(!f->ready || !f->editing || !f->dev.write || !f->dev.flush) return EFS_STATE;
    const unsigned slot=1-f->active;
    zero(&f->diag,sizeof(f->diag));
    if(f->stream.state==1) return EFS_STATE;
    if(!f->touched) { efs_discard(f); return EFS_OK; }
    if(f->overlay.gen==UINT64_MAX)
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_GENERATION,1,0);
    efs_rc rc=lineage_draw(f);
    if(!rc) rc=refresh_pins(f);
    if(rc) return rc;
    /* The publication is prepared in the slot. */
    f->slot_holds=EFS_SLOT_NONE;
    copy_root(&f->slot,&f->overlay);
    ++f->slot.gen;
    const int history=efs_history_enabled(f) && (f->restore_source || work_changed(f));
    if(history) {
        if(!f->slot.history.actor) f->slot.history.actor=EFS_HISTORY_CONTROLLER;
        f->slot.history.predecessor=f->overlay.gen;
        f->slot.incompat|=EFS_FEATURE_HISTORY;
    } else f->slot.history=f->cur.history;
    if(f->lineage_state) {
        move(f->slot.lineage,f->next_lineage,sizeof(f->slot.lineage));
        f->slot.lineage_since=f->slot.gen;
        f->slot.incompat|=EFS_FEATURE_LINEAGE;
    }
    if(f->slot.times) stamp(f,&f->slot);
    /* Dirty pages in object order, then page order: objects are sorted by
       locator, and so are the runs that the publication writes. */
    unsigned dirty_slot[EFS_DIRTY_PAGES], ordered[EFS_DIRTY_PAGES],n=0;
    for(unsigned i=0;i<EFS_DIRTY_PAGES;i++) if(f->dirty[i].used) {
        dirty_slot[i]=object_slot(&f->overlay,f->dirty[i].object);
        if(dirty_slot[i]==EFS_ENTRIES) return EFS_STATE;
        unsigned j=n;
        while(j) {
            unsigned k=ordered[j-1];
            if(dirty_slot[k]<dirty_slot[i] ||
               (dirty_slot[k]==dirty_slot[i] && f->dirty[k].page<f->dirty[i].page)) break;
            ordered[j]=k; --j;
        }
        ordered[j]=i; ++n;
    }
    /* Do allocation/extent-cap checks before any disk write. Draft pages
       allocated earlier in this commit are below the increasing cursor. */
    uint64_t phys[EFS_DIRTY_PAGES],from=EFS_FIRST_DATA;
    if((rc=occupancy(f))) return rc;
    if(n && free_count(f)<n+meta_reserve(f))
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,n+meta_reserve(f),free_count(f));
    for(unsigned i=0;i<n;i++) {
        phys[i]=allocate(f,from);
        if(!phys[i]) return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,n,i);
        from=phys[i]+1;
    }
    f->slot.nrun=0;
    for(unsigned obj=0,j=0;obj<f->overlay.nobj;obj++) {
        const efs_object *a=&f->overlay.objects[obj];
        unsigned start=j;
        while(j<n && obj==dirty_slot[ordered[j]]) ++j;
        efs_object *dest=&f->slot.objects[obj];
        if(f->stream.state==2 && f->stream.object==a->id) {
            dest->first=f->slot.nrun; dest->nr=1;
            if(append(&f->slot,dest->first,(efs_run){0,(uint32_t)page_count(f->stream.size),f->stream.base}))
                continue;
        } else if(remap(&f->slot,dest,a,f,ordered+start,phys+start,j-start)) continue;
        return diagnostic(f,EFS_LIMIT,EFS_DIAG_EXTENTS,EFS_EXTENTS+1,EFS_EXTENTS);
    }
    /* Lay out the trees against the active root and give the blocks it
       cannot share fresh places, still before any write. */
    const uint64_t zone=crash_zone(f);
    for(unsigned t=0;t<EFS_TREES;t++)
        if(!plan_tree(&f->slot,&f->cur,t,zone))
            return diagnostic(f,EFS_LIMIT,EFS_DIAG_ENTRIES,tree_count(&f->slot,t),0);
    if(!allocate_tree(f,&f->slot,zone)) return diagnostic(f,EFS_LIMIT,EFS_DIAG_SPACE,f->nfresh+1,f->nfresh);
    if(before && !before(arg)) return EFS_STOP;
    if(history && (rc=history_pin(f))) return rc;
    for(unsigned i=0;i<n;i++)
        if(!f->dev.write(f->dev.ctx,phys[i],f->pages[ordered[i]])) return unknown(f,EFS_IO,EFS_DIAG_PREPARE_IO);
    if(!store_tree(f,&f->slot,root_block(slot)) || !f->dev.flush(f->dev.ctx)) return unknown(f,EFS_IO,EFS_DIAG_PREPARE_IO);
    if(hook && !hook(arg)) return unknown(f,EFS_STOP,EFS_DIAG_PREPARE_IO);
    uint8_t *b=f->buf;
    zero(b,EFS_BLOCK); move(b,"EIDFS003",8);
    put(b+8,4,3); put(b+12,4,EFS_BLOCK); put(b+16,8,f->dev.blocks);
    put(b+24,8,f->slot.gen); put(b+32,8,root_block(slot));
    put(b+40,8,f->slot.compat); put(b+48,8,f->slot.rocompat); put(b+56,8,f->slot.incompat);
    move(b+64,f->slot.id,16); seal(b);
    if(!f->dev.write(f->dev.ctx,super_block(f,slot),b) || !f->dev.flush(f->dev.ctx))
        return unknown(f,EFS_IO,EFS_DIAG_PUBLICATION);
    set_prev(f,&f->cur);
    copy_root(&f->cur,&f->slot);
    f->active=slot; f->newer_lost=f->lineage_state=0;
    if(f->slot.incompat&EFS_FEATURE_CRASH) f->crash_reserved=1;
    efs_discard(f);
    return EFS_OK;
}

efs_rc efs_commit(efs *f,efs_prepublished hook,void *arg) {
    return commit(f,0,hook,arg);
}

efs_rc efs_commit_before_write(efs *f,efs_prepublished before,void *arg) {
    return commit(f,before,0,arg);
}

efs_rc efs_checkpoint(efs *f) {
    efs_rc rc=efs_begin(f,"/");
    if(rc) return rc;
    f->touched=1;
    rc=efs_commit(f,0,0);
    if(rc && f->ready) efs_discard(f);
    return rc;
}
