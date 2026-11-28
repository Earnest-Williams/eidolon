#include "eid_package.h"
#ifdef EIDOLON_PKG_OBJECTS
#include "eid_object.h"
static uint8_t object_check[PK_SOURCE];
#endif
#include "../src/hash.h"

/* Single controller, no reentry and no simultaneous installer / resolver. */
static uint8_t raw_manifest[EFS_BLOCK], raw_catalog[EFS_BLOCK], file_data[PK_SOURCE];
struct record { char file[PK_FILE+1]; unsigned bytes; uint8_t hash[32]; };
struct manifest {
    char entry[PK_FILE+1];
    unsigned n,which,strict,ndep;
    struct record row[PK_FILES];
    pkg_ref dep[PK_DEPS];
};
struct catalog { unsigned n; pkg_ref row[PK_ACTIVE]; };
_Static_assert(12+2*PK_LABEL+2+PK_FILE < EFS_PATH,"inbox path fits");

static void copy(void *a,const void *b,size_t n) {
    volatile uint8_t *d=a; const uint8_t *s=b; while(n--) *d++=*s++;
}
static int same(const void *a,const void *b,size_t n) {
    const uint8_t *p=a,*q=b; while(n--) if(*p++!=*q++) return 0;
    return 1;
}
static unsigned len(const char *s) { unsigned n=0; while(s[n]) ++n; return n; }
static int cmp(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return (unsigned char)*a-(unsigned char)*b;
}
static int alpha(char c) { return (c>='a'&&c<='z') || (c>='0'&&c<='9'); }
static int word(const char *s,unsigned max) {
    if(!alpha(*s)) return 0;
    for(unsigned i=0;s[i];i++)
        if(i==max || !(alpha(s[i]) || s[i]=='-' || s[i]=='_' || s[i]=='.')) return 0;
    return 1;
}
static char *append(char *d,const char *s) {
    while(*s) *d++=*s++;
    *d=0; return d;
}
static void path(char *d,const char *base,const char *name,const char *version,const char *file) {
    char *p=append(d,base);
    if(name) { *p++='/'; p=append(p,name); }
    if(version) { *p++='/'; p=append(p,version); }
    if(file) { *p++='/'; append(p,file); }
}
static int suffix(const char *file) {
    unsigned n=len(file);
    return n>5 && !cmp(file+n-5,".luau");
}
static int digit(char x) {
    return x>='0'&&x<='9'?x-'0':x>='a'&&x<='f'?x-'a'+10:-1;
}
static int hash_in(const char *s,uint8_t out[32]) {
    if(len(s)!=64) return 0;
    for(unsigned i=0;i<32;i++) {
        int a=digit(s[i*2]),b=digit(s[i*2+1]);
        if(a<0 || b<0) return 0;
        out[i]=(uint8_t)(a*16+b);
    }
    return 1;
}
static char *hash_out(char *s,const uint8_t hash[32]) {
    const char *hex="0123456789abcdef";
    for(unsigned i=0;i<32;i++) { *s++=hex[hash[i]>>4]; *s++=hex[hash[i]&15]; }
    return s;
}
/* Canonical ASCII: LF-terminated lines, single spaces, no implicit fields. */
static int lines_valid(const uint8_t *b,size_t n) {
    if(!n || b[n-1]!='\n') return 0;
    for(size_t i=0;i<n;i++) if(b[i]!='\n' && (b[i]<32 || b[i]>126)) return 0;
    return 1;
}
static char *line(char **cursor,char *end) {
    char *s=*cursor,*p=s;
    while(p<end && *p!='\n') ++p;
    if(p==end) return 0;
    *p=0; *cursor=p+1; return s;
}
static int fields(char *s,char **parts,unsigned n) {
    if(!s || !*s) return 0;
    for(unsigned i=0;i<n;i++) {
        parts[i]=s;
        if(!*s || *s==' ') return 0;
        while(*s && *s!=' ') ++s;
        if(i+1==n) return !*s;
        if(!*s) return 0;
        *s++=0;
    }
    return 0;
}
static int keyline(char **cursor,char *end,const char *key,const char *value) {
    char *f[2];
    return fields(line(cursor,end),f,2) && !cmp(f[0],key) && !cmp(f[1],value);
}
static int count_bytes(const char *s,unsigned *v) {
    if(!*s || (*s=='0' && s[1])) return 0;
    unsigned n=0;
    for(;*s;s++) {
        if(*s<'0' || *s>'9' || n>PK_SOURCE/10) return 0;
        n=n*10+(unsigned)(*s-'0');
    }
    if(n>PK_SOURCE) return 0;
    *v=n; return 1;
}
static int parse_manifest(size_t n,const char *name,const char *version,struct manifest *m) {
    if(!lines_valid(raw_manifest,n)) return 0;
    char *p=(char *)raw_manifest,*end=p+n,*tag=line(&p,end),*f[4];
    m->strict=tag && !cmp(tag,"EIDPKG2");
    m->ndep=0;
    if(!tag || (!m->strict && cmp(tag,"EIDPKG1")) || !keyline(&p,end,"name",name) ||
       !keyline(&p,end,"version",version) || !fields(line(&p,end),f,2) ||
       cmp(f[0],"entry") || !word(f[1],PK_FILE) || !suffix(f[1])) return 0;
    append(m->entry,f[1]); m->n=0; m->which=PK_FILES;
    unsigned total=0;
    while(p<end) {
        if(!fields(line(&p,end),f,4)) return 0;
        if(!cmp(f[0],"dep")) {
            if(!m->strict || m->n || m->ndep==PK_DEPS || !word(f[1],PK_LABEL) ||
               !word(f[2],PK_LABEL) || !cmp(f[1],name) ||
               (m->ndep && cmp(m->dep[m->ndep-1].name,f[1])>=0)) return 0;
            pkg_ref *d=&m->dep[m->ndep++];
            if(!hash_in(f[3],d->hash)) return 0;
            append(d->name,f[1]); append(d->version,f[2]);
            continue;
        }
        if(m->n==PK_FILES) return 0;
        struct record *r=&m->row[m->n];
        if(cmp(f[0],"file") ||
           !count_bytes(f[1],&r->bytes) || !hash_in(f[2],r->hash) ||
           !word(f[3],PK_FILE) || !cmp(f[3],"manifest") ||
           (m->n && cmp(m->row[m->n-1].file,f[3])>=0) ||
           r->bytes>PK_TOTAL-total) return 0;
        append(r->file,f[3]); total+=r->bytes;
        if(!cmp(m->entry,r->file)) {
            if(!r->bytes) return 0;
            m->which=m->n;
        }
        ++m->n;
    }
    return m->which<m->n;
}
static int parse_catalog(size_t n,struct catalog *c) {
    if(!lines_valid(raw_catalog,n)) return 0;
    char *p=(char *)raw_catalog,*end=p+n,*tag=line(&p,end),*f[3];
    if(!tag || cmp(tag,"EIDCAT1")) return 0;
    c->n=0;
    while(p<end) {
        if(c->n==PK_ACTIVE) return 0;
        pkg_ref *a=&c->row[c->n];
        if(!fields(line(&p,end),f,3) || !word(f[0],PK_LABEL) || !word(f[1],PK_LABEL) ||
           !hash_in(f[2],a->hash) || (c->n && cmp(c->row[c->n-1].name,f[0])>=0)) return 0;
        append(a->name,f[0]); append(a->version,f[1]); ++c->n;
    }
    return 1;
}
static int read_file(efs *fs,unsigned draft,const char *p,uint8_t *b,size_t cap,size_t *n) {
    efs_info info;
    int rc=efs_stat(fs,draft,0,p,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size>cap) return EFS_FORMAT;
    rc=efs_read(fs,draft,p,0,b,(size_t)info.size,n);
    return rc?rc:*n!=info.size?EFS_IO:EFS_OK;
}
static int installed(efs *fs,unsigned draft,const char *name,const char *version,
                     const uint8_t *digest,struct manifest *m) {
    char p[EFS_PATH];
    size_t n=0;
    path(p,"/pkg",name,version,"manifest");
    int rc=read_file(fs,draft,p,raw_manifest,sizeof(raw_manifest),&n);
    if(rc) return rc;
    if(digest) {
        uint8_t hash[32];
        tw_hash(raw_manifest,(unsigned)n,hash);
        if(!same(hash,digest,32)) return EFS_FORMAT;
    }
    return parse_manifest(n,name,version,m)?EFS_OK:EFS_FORMAT;
}
static int check_deps(efs *fs,const struct manifest *m) {
    struct manifest target;
    for(unsigned i=0;i<m->ndep;i++) {
        const pkg_ref *d=&m->dep[i];
        int rc=installed(fs,0,d->name,d->version,d->hash,&target);
        if(rc) return rc;
        if(!target.strict) return EFS_UNSUPPORTED;
    }
    return EFS_OK;
}
static int catalog(efs *fs,unsigned draft,struct catalog *c) {
    size_t n=0;
    int rc=read_file(fs,draft,"/pkg/.catalog",raw_catalog,sizeof(raw_catalog),&n);
    if(rc==EFS_MISSING) { c->n=0; return EFS_OK; }
    return rc?rc:parse_catalog(n,c)?EFS_OK:EFS_FORMAT;
}
static int replace_catalog(efs *fs,struct catalog *c,const char *name,const char *version,const uint8_t digest[32]) {
    unsigned pos=0;
    while(pos<c->n && cmp(c->row[pos].name,name)<0) ++pos;
    if(pos==c->n || cmp(c->row[pos].name,name)) {
        if(c->n==PK_ACTIVE) return EFS_LIMIT;
        for(unsigned j=c->n++;j>pos;j--) copy(&c->row[j],&c->row[j-1],sizeof(c->row[0]));
    }
    pkg_ref *a=&c->row[pos];
    append(a->name,name); append(a->version,version); copy(a->hash,digest,32);
    char *p=append((char *)raw_catalog,"EIDCAT1\n");
    for(unsigned i=0;i<c->n;i++) {
        p=append(p,c->row[i].name); *p++=' ';
        p=append(p,c->row[i].version); *p++=' ';
        p=hash_out(p,c->row[i].hash); *p++='\n';
    }
    int rc=efs_create(fs,"/pkg/.catalog",EFS_FILE);
    if(rc && rc!=EFS_EXISTS) return rc;
    return efs_replace(fs,"/pkg/.catalog",raw_catalog,(size_t)(p-(char *)raw_catalog));
}
static int mkdir(efs *fs,const char *p,int fresh) {
    int rc=efs_create(fs,p,EFS_DIR);
    if(!fresh && rc==EFS_EXISTS) {
        efs_info info;
        rc=efs_stat(fs,1,0,p,&info);
        if(!rc && info.kind!=EFS_DIR) rc=EFS_KIND;
    }
    return rc;
}
static int verified(efs *fs,unsigned work,const char *p,const struct record *r) {
    uint8_t hash[32]; size_t n=0;
    int rc=read_file(fs,work,p,file_data,sizeof(file_data),&n);
    if(rc) return rc;
    if(n!=r->bytes) return EFS_FORMAT;
    tw_hash(file_data,(unsigned)n,hash);
    return same(hash,r->hash,32)?EFS_OK:EFS_FORMAT;
}
static int read_payload(efs *fs,unsigned work,const char *name,const char *version,const struct record *r) {
#ifdef EIDOLON_PKG_OBJECTS
    (void)name; (void)version;
    int rc=eo_pool(fs,work);
    return rc?rc:eo_read(fs,work,r->hash,r->bytes,file_data,sizeof(file_data));
#else
    char p[EFS_PATH]; path(p,"/pkg",name,version,r->file);
    return verified(fs,work,p,r);
#endif
}
static int textual(const uint8_t *p,unsigned n) {
    for(unsigned i=0;i<n;i++) if(!p[i]) return 0;
    return 1;
}
static int reject(efs *fs,int rc) { efs_discard(fs); return rc; }
static int publish(efs *fs,pkg_health health,efs_prepublished hook,void *arg,const char **why) {
    *why="health";
    /* No other controller request or writer can run while health is active.
       The worker reads this very draft and cannot change it. Commit it as-is. */
    if(health && !health(arg)) return reject(fs,EFS_DENIED);
    *why="publish";
    int rc=efs_commit(fs,hook,arg);
    return rc?reject(fs,rc):EFS_OK;
}
int pkg_install(efs *fs,const char *name,const char *version,pkg_health health,efs_prepublished hook,void *arg,const char **why) {
    struct manifest m;
    struct catalog c;
    char p[EFS_PATH];
    size_t n=0;
    uint8_t digest[32];
    *why="identifier";
    if(!word(name,PK_LABEL) || !word(version,PK_LABEL)) return EFS_PATH_ERROR;
    *why="catalog";
    int rc=catalog(fs,0,&c);
    if(rc) return rc;
#ifdef EIDOLON_PKG_OBJECTS
    *why="object-pool";
    if(c.n && (rc=eo_pool(fs,0))) return rc;
#endif
    *why="manifest";
    path(p,"/work/inbox",name,version,"manifest");
    rc=read_file(fs,0,p,raw_manifest,sizeof(raw_manifest),&n);
    if(rc) return rc;
    tw_hash(raw_manifest,(unsigned)n,digest);
    if(!parse_manifest(n,name,version,&m)) return EFS_FORMAT;
    *why="dependency";
    if((rc=check_deps(fs,&m))) return rc;
    /* The parser split the manifest in place. Re-read the canonical exact bytes. */
    rc=read_file(fs,0,p,raw_manifest,sizeof(raw_manifest),&n);
    if(rc) return rc;

    *why="draft";
    rc=efs_begin(fs,"/");
    if(rc) return rc;
    if((rc=mkdir(fs,"/pkg",0))) return reject(fs,rc);
#ifdef EIDOLON_PKG_OBJECTS
    *why="object-pool";
    if((rc=eo_pool_open_draft(fs))) return reject(fs,rc);
#endif
    path(p,"/pkg",name,0,0);
    if((rc=mkdir(fs,p,0))) return reject(fs,rc);
    *why="immutable-version";
    path(p,"/pkg",name,version,0);
    if((rc=mkdir(fs,p,1))) return reject(fs,rc);
    *why="payload-hash";
    for(unsigned i=0;i<m.n;i++) {
        const struct record *r=&m.row[i];
        path(p,"/work/inbox",name,version,r->file);
        if((rc=verified(fs,0,p,r))) return reject(fs,rc);
        if(i==m.which && !textual(file_data,r->bytes)) return reject(fs,EFS_FORMAT);
#ifdef EIDOLON_PKG_OBJECTS
        if((rc=eo_put(fs,r->hash,file_data,r->bytes,object_check,sizeof(object_check))))
            return reject(fs,rc);
#else
        path(p,"/pkg",name,version,r->file);
        if((rc=efs_create(fs,p,EFS_FILE)) || (rc=efs_replace(fs,p,file_data,r->bytes)) ||
           (rc=verified(fs,1,p,r))) return reject(fs,rc);
#endif
    }
    *why="manifest-copy";
    path(p,"/pkg",name,version,"manifest");
    if((rc=efs_create(fs,p,EFS_FILE)) || (rc=efs_replace(fs,p,raw_manifest,n))) return reject(fs,rc);
    uint8_t manifest_check[32]; size_t got=0;
    rc=read_file(fs,1,p,file_data,EFS_BLOCK,&got);
    if(rc) return reject(fs,rc);
    tw_hash(file_data,(unsigned)got,manifest_check);
    if(got!=n || !same(digest,manifest_check,32)) return reject(fs,EFS_FORMAT);
    *why="catalog-draft";
    if((rc=replace_catalog(fs,&c,name,version,digest))) return reject(fs,rc);
    return publish(fs,health,hook,arg,why);
}
int pkg_activate(efs *fs,const char *name,const char *version,pkg_health health,efs_prepublished hook,void *arg,const char **why) {
    struct manifest m;
    struct catalog c;
    char p[EFS_PATH];
    size_t n=0;
    uint8_t digest[32];
    *why="identifier";
    if(!word(name,PK_LABEL) || !word(version,PK_LABEL)) return EFS_PATH_ERROR;
    *why="catalog";
    int rc=catalog(fs,0,&c);
    if(rc) return rc;
    *why="manifest";
    path(p,"/pkg",name,version,"manifest");
    rc=read_file(fs,0,p,raw_manifest,sizeof(raw_manifest),&n);
    if(rc) return rc;
    tw_hash(raw_manifest,(unsigned)n,digest);
    if(!parse_manifest(n,name,version,&m)) return EFS_FORMAT;
    *why="dependency";
    if((rc=check_deps(fs,&m))) return rc;
    *why="payload-hash";
    for(unsigned i=0;i<m.n;i++) {
        if((rc=read_payload(fs,0,name,version,&m.row[i]))) return rc;
        if(i==m.which && !textual(file_data,m.row[i].bytes)) return EFS_FORMAT;
    }
    int unchanged=0;
    for(unsigned i=0;i<c.n;i++) if(!cmp(c.row[i].name,name) && !cmp(c.row[i].version,version)) {
        if(!same(c.row[i].hash,digest,32)) return EFS_FORMAT;
        unchanged=1;
    }
    if(unchanged && !health) return EFS_OK;
    *why="catalog-draft";
    if((rc=efs_begin(fs,"/"))) return rc;
    if(!unchanged && (rc=replace_catalog(fs,&c,name,version,digest))) return reject(fs,rc);
    return publish(fs,health,hook,arg,why);
}
static int version_metadata(efs *fs,const struct catalog *c,const char *name,const char *version,
                            struct manifest *m,pkg_report *out) {
    char p[EFS_PATH];
    size_t n=0;
    path(p,"/pkg",name,version,"manifest");
    int rc=read_file(fs,0,p,raw_manifest,sizeof(raw_manifest),&n);
    if(rc) return rc;
    tw_hash(raw_manifest,(unsigned)n,out->ref.hash);
    if(!parse_manifest(n,name,version,m)) return EFS_FORMAT;
    out->active=0;
    for(unsigned i=0;i<c->n;i++) {
        const pkg_ref *a=&c->row[i];
        if(!cmp(a->name,name) && !cmp(a->version,version)) {
            if(!same(a->hash,out->ref.hash,32)) return EFS_FORMAT;
            out->active=1;
            break;
        }
    }
    append(out->ref.name,name); append(out->ref.version,version);
    append(out->entry,m->entry);
    out->type=PK_REPORT_VERSION;
    out->strict=m->strict;
    return EFS_OK;
}
/* Enumerate committed manifest paths only; stage files and tombstones
   are not installed versions. The caller controls whether to stop early. */
static int next_version(efs *fs,const struct catalog *c,unsigned *cursor,
                        struct manifest *m,pkg_report *out,int *found) {
    const efs_item *item;
    *found=0;
    while((item=efs_entry(fs,0,(*cursor)++))) {
        const char *s=item->path;
        if(item->kind!=EFS_FILE || len(s)<5 || !same(s,"/pkg/",5)) continue;
        char n[PK_LABEL+1],v[PK_LABEL+1];
        unsigned j=0; s+=5;
        while(*s && *s!='/' && j<PK_LABEL) n[j++]=*s++;
        n[j]=0;
        if(*s!='/') continue;
        ++s; j=0;
        while(*s && *s!='/' && j<PK_LABEL) v[j++]=*s++;
        v[j]=0;
        if(cmp(s,"/manifest")) continue;
        if(!word(n,PK_LABEL) || !word(v,PK_LABEL)) return EFS_FORMAT;
        *found=1;
        return version_metadata(fs,c,n,v,m,out);
    }
    return EFS_OK;
}
static int pins(efs *fs,const struct catalog *c,const char *name,const char *version,
                pkg_emit emit,void *ctx,pkg_report *first) {
    unsigned cursor=0;
    int found,rc;
    struct manifest m;
    pkg_report row;
    for(;;) {
        rc=next_version(fs,c,&cursor,&m,&row,&found);
        if(rc || !found) return rc;
        for(unsigned k=0;k<m.ndep;k++)
            if(!cmp(m.dep[k].name,name) && !cmp(m.dep[k].version,version)) {
                row.type=PK_REPORT_BLOCKER;
                if(first) { *first=row; return EFS_DENIED; }
                emit(ctx,&row);
                break;
            }
    }
}
int pkg_inspect(efs *fs,unsigned op,const char *name,const char *version,pkg_emit emit,void *ctx) {
    if(op>PK_QUERY_PINS || !emit || (op!=PK_QUERY_LIST &&
       (!name || !version || !word(name,PK_LABEL) || !word(version,PK_LABEL)))) return EFS_PATH_ERROR;
    struct catalog c;
    int rc=catalog(fs,0,&c);
    if(rc) return rc;
    struct manifest m;
    pkg_report row;
    if(op==PK_QUERY_LIST) {
        /* Preflight catalog entries so a dangling active target isn't
           mistaken for an empty or merely inactive inventory. */
        for(unsigned i=0;i<c.n;i++) {
            const pkg_ref *a=&c.row[i];
            rc=installed(fs,0,a->name,a->version,a->hash,&m);
            if(rc) return rc;
        }
        unsigned cursor=0;
        int found;
        for(;;) {
            rc=next_version(fs,&c,&cursor,&m,&row,&found);
            if(rc || !found) return rc;
            emit(ctx,&row);
        }
    }
    rc=version_metadata(fs,&c,name,version,&m,&row);
    if(rc) return rc;
    emit(ctx,&row);
    if(op==PK_QUERY_PINS) return pins(fs,&c,name,version,emit,ctx,0);
    for(unsigned i=0;i<m.ndep;i++) {
        pkg_report dep={0};
        dep.ref=m.dep[i];
        dep.type=PK_REPORT_DEPENDENCY;
        emit(ctx,&dep);
    }
    return EFS_OK;
}
#ifdef EIDOLON_PKG_OBJECTS
int pkg_retire(efs *fs,const char *name,const char *version,const char **why,pkg_report *blocker) {
    *why="identifier";
    if(!word(name,PK_LABEL) || !word(version,PK_LABEL)) return EFS_PATH_ERROR;
    struct catalog c;
    *why="catalog";
    int rc=catalog(fs,0,&c);
    if(rc) return rc;
    *why="active-version";
    for(unsigned i=0;i<c.n;i++) if(!cmp(c.row[i].name,name) && !cmp(c.row[i].version,version))
        return EFS_DENIED;
    pkg_report ignored;
    *why="dependency-scan";
    if((rc=pins(fs,&c,name,version,0,0,blocker?blocker:&ignored))) {
        if(rc==EFS_DENIED) *why="dependency-pinned";
        return rc;
    }
    *why="object-pool";
    if((rc=eo_pool(fs,0))) return rc;
    char p[EFS_PATH];
    path(p,"/pkg",name,version,"manifest");
    /* Retain the empty version directory as a tombstone; do not collect
       payload objects or let a retired name acquire different contents. */
    *why="retire";
    if((rc=efs_begin(fs,"/"))) return rc;
    if((rc=efs_unlink(fs,p))) return reject(fs,rc);
    return publish(fs,0,0,0,why);
}
#endif
int pkg_resolve(efs *fs,unsigned draft,const pkg_ref *parent,const char *name,pkg_ref *out) {
    if(!word(name,PK_LABEL)) return EFS_PATH_ERROR;
    struct manifest m;
    int rc;
    if(parent) {
        rc=installed(fs,draft,parent->name,parent->version,parent->hash,&m);
        if(rc) return rc;
        if(m.strict) {
            for(unsigned i=0;i<m.ndep;i++) if(!cmp(m.dep[i].name,name)) {
                *out=m.dep[i];
                rc=installed(fs,draft,out->name,out->version,out->hash,&m);
                return rc?rc:m.strict?EFS_OK:EFS_UNSUPPORTED;
            }
            return EFS_DENIED;
        }
    }
    struct catalog c;
    rc=catalog(fs,draft,&c);
    if(rc) return rc;
    for(unsigned i=0;i<c.n;i++) if(!cmp(c.row[i].name,name)) {
        *out=c.row[i];
        return installed(fs,draft,out->name,out->version,out->hash,&m);
    }
    return EFS_MISSING;
}
int pkg_read_ref(efs *fs,unsigned draft,const pkg_ref *a,const char *module,uint64_t offset,
                 void *out,size_t cap,size_t *got,uint64_t *total) {
    *got=0; *total=0;
    if(module && (!word(module,PK_FILE) || !suffix(module))) return EFS_PATH_ERROR;
    struct manifest m;
    int rc=installed(fs,draft,a->name,a->version,a->hash,&m);
    if(rc) return rc;
    unsigned which=m.which;
    if(module) {
        for(which=0;which<m.n && cmp(m.row[which].file,module);++which) {}
        if(which==m.n) return EFS_MISSING;
        /* The entry has exactly one cache identity: the package name. */
        if(which==m.which) return EFS_DENIED;
    }
    const struct record *r=&m.row[which];
    if((rc=read_payload(fs,draft,a->name,a->version,r))) return rc;
    if(!textual(file_data,r->bytes)) return EFS_FORMAT;
    *total=r->bytes;
    if(offset>=r->bytes) return EFS_OK;
    size_t take=r->bytes-(size_t)offset;
    if(take>cap) take=cap;
    copy(out,file_data+(size_t)offset,take); *got=take; return EFS_OK;
}

int pkg_read(efs *fs,unsigned draft,const char *name,const char *module,uint64_t offset,
             void *out,size_t cap,size_t *got,uint64_t *total) {
    /* Old shell binaries must not run strict packages using ambient imports. */
    pkg_ref a;
    int rc=pkg_resolve(fs,draft,0,name,&a);
    if(rc) return rc;
    struct manifest m;
    rc=installed(fs,draft,a.name,a.version,a.hash,&m);
    if(rc || m.strict) return rc?rc:EFS_UNSUPPORTED;
    return pkg_read_ref(fs,draft,&a,module,offset,out,cap,got,total);
}
