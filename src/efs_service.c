#include "efs_service_internal.h"
enum { TX=1,VER,OBJ };
_Static_assert((int)EFS_OK==ES_OK && (int)EFS_STALE==ES_STALE,"error ABI");
static unsigned length(const char *p) {
    if(!p) return 0;
    for(unsigned i=0;i<EFS_PATH;i++) if(!p[i]) return i;
    return 0;
}
static void name(char *out,const char *p) {
    unsigned i=0;
    do { out[i]=p[i]; } while(p[i++] && i<EFS_PATH);
}
static int within(const char *p,const char *root) {
    if(!length(p) || p[0]!='/') return 0;
    if(root[0] && !root[1]) return 1;
    unsigned i=0;
    while(root[i] && root[i]==p[i]) ++i;
    return !root[i] && (!p[i] || p[i]=='/');
}
static es_session *session(efs_service *s,uint64_t o) {
    if(o) for(unsigned i=0;i<ES_SESSIONS;i++) if(s->sessions[i].owner==o) return &s->sessions[i];
    return 0;
}
static es_slot *slot(efs_service *s,uint64_t o,uint64_t token,unsigned kind) {
    if(o && token) for(unsigned i=0;i<ES_HANDLES;i++) {
        es_slot *h=&s->slots[i];
        if(h->token==token && h->owner==o && h->kind==kind) return h;
    }
    return 0;
}
static int live_mount(const efs_service *s,const es_slot *h) {
    return h && s->disk && s->disk->ready && h->mount_serial==s->disk->mount_serial;
}
static es_slot *live_slot(efs_service *s,uint64_t o,uint64_t token,unsigned kind) {
    es_slot *h=slot(s,o,token,kind);
    return live_mount(s,h)?h:0;
}
static es_slot *make(efs_service *s,uint64_t o,unsigned kind) {
    if(s->issued!=UINT64_MAX) for(unsigned i=0;i<ES_HANDLES;i++) {
        es_slot *h=&s->slots[i];
        if(h->token && (live_mount(s,h) || h->token==s->writer)) continue;
        h->owner=o; h->token=++s->issued; h->kind=kind; h->flags=0; h->parent=0;
        h->generation=0; h->mount_serial=s->disk->mount_serial;
        h->path[0]=0; return h;
    }
    return 0;
}
static es_slot *current_tx(efs_service *s,uint64_t o,uint64_t token) {
    es_slot *h=live_slot(s,o,token,TX);
    return h && efs_lineage_current(s->disk,h->lineage)?h:0;
}
int es_transaction_current(efs_service *s,uint64_t o,es_transaction t) {
    return current_tx(s,o,t.value)!=0;
}
int es_transaction_lineage(efs_service *s,uint64_t o,es_transaction t,uint8_t out[16]) {
    const es_slot *h=slot(s,o,t.value,TX);
    if(!h || !out) return ES_STALE;
    for(unsigned i=0;i<16;i++) out[i]=h->lineage[i];
    return ES_OK;
}
static void close_tree(efs_service *s,es_slot *h) {
    for(unsigned i=0;i<ES_HANDLES;i++) if(s->slots[i].parent==h->token) s->slots[i].token=0;
    h->token=0;
}
void es_bind(efs_service *s,efs *disk) {
    /* Replacement retires our live writer, not a resident draft that
       was opened independently, possibly after the old mount ended. */
    if(s->writer) for(unsigned i=0;i<ES_HANDLES;i++) {
        const es_slot *t=&s->slots[i];
        if(t->token!=s->writer || t->kind!=TX) continue;
        if(live_mount(s,t)) efs_discard(s->disk);
        break;
    }
    s->disk=disk; s->writer=s->stream=0;
    for(unsigned i=0;i<ES_HANDLES;i++) s->slots[i].token=0;
    for(unsigned i=0;i<ES_SESSIONS;i++) s->sessions[i].owner=0;
}
int es_grant(efs_service *s,uint64_t o,const char *scope,unsigned flags) {
    if(!s->disk || !o || session(s,o) || !length(scope) || flags&~ES_STAGE_DISK) return ES_STATE;
    efs_info a;
    int rc=efs_stat(s->disk,0,0,scope,&a);
    if(rc) return rc;
    if(a.kind!=EFS_DIR) return ES_KIND;
    for(unsigned i=0;i<ES_SESSIONS;i++) if(!s->sessions[i].owner) {
        s->sessions[i].owner=o; s->sessions[i].flags=flags; name(s->sessions[i].scope,scope);
        return ES_OK;
    }
    return ES_LIMIT;
}
void es_disconnect(efs_service *s,uint64_t o) {
    es_session *sessionp=session(s,o);
    if(!sessionp) return;
    es_slot *t=slot(s,o,s->writer,TX);
    if(t) (void)es_abort(s,o,(es_transaction){t->token});
    for(unsigned i=0;i<ES_HANDLES;i++) if(s->slots[i].owner==o) s->slots[i].token=0;
    sessionp->owner=0;
}
/* Retirement is service-local. A remount already discarded the old
   draft; touching the new mount here could discard somebody else's work. */
static void reap_stale_writer(efs_service *s) {
    if(!s->writer) return;
    for(unsigned i=0;i<ES_HANDLES;i++) {
        es_slot *h=&s->slots[i];
        if(h->token!=s->writer || h->kind!=TX) continue;
        if(live_mount(s,h)) return;
        close_tree(s,h);
        break;
    }
    s->writer=s->stream=0;
}
int es_begin(efs_service *s,uint64_t o,es_transaction *out) {
    es_session *a=session(s,o);
    if(!a || !out) return ES_DENIED;
    out->value=0;
    if(!s->disk->ready || !s->disk->dev.write || !s->disk->dev.flush) return ES_STATE;
    reap_stale_writer(s);
    if(s->writer) return ES_STATE;
    es_slot *t=make(s,o,TX);
    if(!t) return ES_LIMIT;
    int rc=efs_lineage(s->disk,t->lineage,0);
    if(!rc) rc=efs_begin(s->disk,a->scope);
    if(rc) { t->token=0; return rc; }
    out->value=s->writer=t->token; return ES_OK;
}
int es_version_open(efs_service *s,uint64_t o,uint64_t generation,es_version *out) {
    es_session *a=session(s,o);
    if(!a || !out) return ES_DENIED;
    out->value=0;
    if(!generation) generation=efs_generation(s->disk);
    efs_info info;
    int rc=efs_stat(s->disk,0,generation,a->scope,&info);
    if(rc) return rc;
    es_slot *v=make(s,o,VER);
    if(!v) return ES_LIMIT;
    v->generation=generation; out->value=v->token; return ES_OK;
}
int es_version_close(efs_service *s,uint64_t o,es_version v) {
    es_slot *h=slot(s,o,v.value,VER);
    if(!h) return ES_STALE;
    int rc=live_mount(s,h)?ES_OK:ES_STALE;
    close_tree(s,h); return rc;
}
int es_open(efs_service *s,uint64_t o,es_transaction t,es_version v,const char *path,es_object *out) {
    es_session *a=session(s,o);
    if(!a || !out) return ES_DENIED;
    out->value=0;
    if(!within(path,a->scope)) return ES_DENIED;
    if(!!t.value==!!v.value) return ES_STATE;
    es_slot *p=t.value?current_tx(s,o,t.value):live_slot(s,o,v.value,VER);
    if(!p) return ES_STALE;
    efs_info info;
    int rc=efs_stat(s->disk,!!t.value,p->generation,path,&info);
    if(rc) return rc;
    es_slot *h=make(s,o,OBJ);
    if(!h) return ES_LIMIT;
    h->parent=p->token; h->generation=p->generation;
    name(h->path,path); out->value=h->token; return ES_OK;
}
int es_close(efs_service *s,uint64_t o,es_object ob) {
    es_slot *h=slot(s,o,ob.value,OBJ);
    if(!h) return ES_STALE;
    int rc=live_mount(s,h)?ES_OK:ES_STALE;
    if(!rc && s->stream==ob.value && s->disk->stream.state==1) return ES_STATE;
    h->token=0; return rc;
}
int es_create(efs_service *s,uint64_t o,es_transaction t,const char *path,unsigned kind) {
    es_slot *tx=current_tx(s,o,t.value);
    if(!tx) return ES_STALE;
    if(tx->flags) return ES_DENIED;
    return efs_create(s->disk,path,kind);
}
int es_stat(efs_service *s,uint64_t o,es_object ob,es_info *out) {
    es_slot *h=live_slot(s,o,ob.value,OBJ);
    if(!h || !out || (!h->generation && !current_tx(s,o,h->parent))) return ES_STALE;
    efs_info info;
    int rc=efs_stat(s->disk,!h->generation,h->generation,h->path,&info);
    if(!rc) *out=(es_info){info.size,info.kind,info.created,info.modified,info.timed};
    return rc;
}
int es_read(efs_service *s,uint64_t o,es_object ob,uint64_t off,void *out,size_t n,size_t *got) {
    es_slot *h=live_slot(s,o,ob.value,OBJ);
    if(!h) return ES_STALE;
    if(!h->generation && !current_tx(s,o,h->parent)) return ES_STALE;
    return h->generation?efs_read_version(s->disk,h->generation,h->path,off,out,n,got):
                         efs_read(s->disk,1,h->path,off,out,n,got);
}
static int draft(efs_service *s,uint64_t o,es_object ob,es_slot **out) {
    es_slot *h=live_slot(s,o,ob.value,OBJ);
    if(!h) return ES_STALE;
    if(h->generation) return ES_DENIED;
    es_slot *t=current_tx(s,o,h->parent);
    if(!t) return ES_STALE;
    if(t->flags) return ES_DENIED;
    *out=h; return ES_OK;
}
int es_replace(efs_service *s,uint64_t o,es_object ob,const void *p,size_t n) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    return rc?rc:(int)efs_replace(s->disk,h->path,p,n);
}
int es_resize(efs_service *s,uint64_t o,es_object ob,uint64_t n) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    return rc?rc:(int)efs_resize(s->disk,h->path,n);
}
int es_write(efs_service *s,uint64_t o,es_object ob,uint64_t at,const void *p,size_t n) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    return rc?rc:(int)efs_write(s->disk,h->path,at,p,n);
}
int es_stream_open(efs_service *s,uint64_t o,es_object ob,uint64_t n) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    if(rc) return rc;
    es_session *a=session(s,o);
    if(!a || !(a->flags&ES_STAGE_DISK)) return ES_DENIED;
    rc=efs_stream_begin(s->disk,h->path,n);
    if(!rc) s->stream=ob.value;
    return rc;
}
int es_stream_push(efs_service *s,uint64_t o,es_object ob,const void *p,size_t n) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    if(rc || s->stream!=ob.value) return rc?rc:ES_DENIED;
    return efs_stream_push(s->disk,p,n);
}
int es_stream_close(efs_service *s,uint64_t o,es_object ob) {
    es_slot *h;
    int rc=draft(s,o,ob,&h);
    if(rc || s->stream!=ob.value) return rc?rc:ES_DENIED;
    return efs_stream_finish(s->disk);
}
int es_seal(efs_service *s,uint64_t o,es_transaction t) {
    es_slot *h=current_tx(s,o,t.value);
    if(!h) return ES_STALE;
    if(!s->disk->ready || !s->disk->editing || s->disk->stream.state==1) return ES_STATE;
    h->flags=1; return ES_OK;
}
int es_abort(efs_service *s,uint64_t o,es_transaction t) {
    es_slot *h=slot(s,o,t.value,TX);
    if(!h) return ES_STALE;
    int rc=live_mount(s,h)?ES_OK:ES_STALE;
    if(!rc) efs_discard(s->disk);
    close_tree(s,h); s->writer=s->stream=0; return rc;
}
int es_publish(efs_service *s,uint64_t o,es_transaction t,efs_prepublished hook,void *args) {
    es_slot *h=current_tx(s,o,t.value);
    if(!h) return ES_STALE;
    if(!h->flags) return ES_DENIED;
    uint64_t target=s->disk->roots[1-s->disk->active].gen;
    if(target && s->disk->touched && !efs_has_pin(s->disk,target)) for(unsigned i=0;i<ES_HANDLES;i++) {
        const es_slot *v=&s->slots[i];
        if(v->token && live_mount(s,v) && v->kind==VER && v->generation==target) return ES_PINNED;
    }
    int rc=efs_commit(s->disk,hook,args);
    if(!s->disk->ready) {
        for(unsigned i=0;i<ES_HANDLES;i++) s->slots[i].token=0;
        s->writer=s->stream=0;
    } else if(!rc) {
        close_tree(s,h); s->writer=s->stream=0;
    }
    return rc;
}
