#include "eid_dispatch.h"

void eid_dispatch(efs *fs,efs_service *svc,uint64_t owner,const char *scope,es_transaction *tx,int *sealed,const ei_request *q,ei_reply *a) {
    a->rc=ES_STATE;
    if(q->n>EI_DATA) return;
    unsigned operation=q->op;
    const int published=operation==EI_PUBLISHED_STAT || operation==EI_PUBLISHED_READ;
    if(operation==EI_PUBLISHED_STAT) operation=EI_STAT;
    if(operation==EI_PUBLISHED_READ) operation=EI_READ;
    switch(operation) {
    case EI_GENERATION: a->value=efs_generation(fs); a->rc=ES_OK; return;
    case EI_BEGIN:
        if(!tx->value) a->rc=es_begin(svc,owner,tx);
        return;
    case EI_SEAL:
        a->rc=es_seal(svc,owner,*tx);
        if(!a->rc) *sealed=1;
        return;
    case EI_DISCARD:
        a->rc=es_abort(svc,owner,*tx);
        if(!a->rc) { tx->value=0; *sealed=0; }
        return;
    case EI_READ: case EI_STAT: case EI_WRITE: case EI_WRITE_AT: case EI_MKDIR: break;
    default: a->rc=ES_DENIED; return;
    }
    char path[EI_PATH];
    unsigned n=0,i=0;
    if(!q->path[0]) { a->rc=ES_PATH; return; }
    if(q->path[0]!='/') {
        while(n<EI_PATH-2 && scope[n]) { path[n]=scope[n]; ++n; }
        if(scope[n]) { a->rc=ES_PATH; return; }
        if(n>1) path[n++]='/';
    }
    while(n<EI_PATH-1 && q->path[i]) path[n++]=q->path[i++];
    if(q->path[i]) { a->rc=ES_PATH; return; }
    path[n]=0;
    const int writing=operation==EI_WRITE || operation==EI_WRITE_AT;
    if(operation==EI_WRITE_AT && (q->offset>(uint64_t)UINT32_MAX*4096 || q->n>(uint64_t)UINT32_MAX*4096-q->offset)) { a->rc=ES_LIMIT; return; }
    if((writing || operation==EI_MKDIR) && (!tx->value || *sealed)) return;
    if(operation==EI_MKDIR) { a->rc=es_create(svc,owner,*tx,path,ES_DIR); return; }
    es_version ver={0};
    es_transaction view={published?0:tx->value};
    if(!view.value && (a->rc=es_version_open(svc,owner,0,&ver))) return;
    es_object object={0};
    a->rc=es_open(svc,owner,view,ver,path,&object);
    if(a->rc==ES_MISSING && writing) {
        a->rc=es_create(svc,owner,*tx,path,ES_FILE);
        if(!a->rc) a->rc=es_open(svc,owner,view,ver,path,&object);
    }
    if(!a->rc) {
        switch(operation) {
        case EI_WRITE: a->rc=es_replace(svc,owner,object,q->bytes,q->n); break;
        case EI_WRITE_AT: a->rc=es_write(svc,owner,object,q->offset,q->bytes,q->n); break;
        case EI_READ: {
            size_t got=0;
            a->rc=es_read(svc,owner,object,q->offset,a->bytes,q->n,&got);
            if(!a->rc) a->n=(unsigned)got;
            break;
        }
        case EI_STAT: {
            es_info info;
            a->rc=es_stat(svc,owner,object,&info);
            if(!a->rc) {
                a->value=info.size; a->kind=info.kind;
                /* On a timed volume the reply carries created then modified,
                   little-endian UTC nanoseconds (0 unknown). */
                if(info.timed) {
                    for(unsigned i=0;i<8;i++) {
                        a->bytes[i]=(unsigned char)(info.created>>(8*i));
                        a->bytes[8+i]=(unsigned char)(info.modified>>(8*i));
                    }
                    a->n=16;
                }
            }
            break;
        }
        }
    }
    if(object.value) (void)es_close(svc,owner,object);
    if(ver.value) (void)es_version_close(svc,owner,ver);
}
