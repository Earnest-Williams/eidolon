#include "efs_worker.h"
#include "efs_service_internal.h"
static int name_terminated(const char *p) {
    for(unsigned i=0;i<EW_NAME;i++) if(!p[i]) return i!=0;
    return 0;
}
ew_reply ew_dispatch(efs_service *s,uint64_t owner,const ew_request *q) {
    ew_reply a={.rc=ES_STATE};
    if(!s->disk || !q || q->n>EW_PAYLOAD || (q->op!=EW_PUSH && q->n)) return a;
    s->disk->diag=(efs_diag){0};
    es_transaction t={q->txn};
    es_object o={q->object};
    switch(q->op) {
    case EW_BEGIN:
        a.rc=es_begin(s,owner,&t); a.token=t.value; break;
    case EW_CREATE:
        if(!name_terminated(q->path) || q->arg>ES_DIR) { a.rc=ES_PATH; break; }
        a.rc=es_create(s,owner,t,q->path,(unsigned)q->arg); break;
    case EW_OPEN:
        if(!name_terminated(q->path)) { a.rc=ES_PATH; break; }
        a.rc=es_open(s,owner,t,(es_version){0},q->path,&o); a.token=o.value; break;
    case EW_STREAM: a.rc=es_stream_open(s,owner,o,q->arg); break;
    case EW_PUSH: a.rc=es_stream_push(s,owner,o,q->data,q->n); break;
    case EW_FINISH: a.rc=es_stream_close(s,owner,o); break;
    case EW_SEAL: a.rc=es_seal(s,owner,t); break;
    case EW_PUBLISH: a.rc=ES_DENIED; break; /* deliberate, never relayed */
    case EW_STAT: {
        es_info info;
        a.rc=es_stat(s,owner,o,&info);
        if(!a.rc) a.value=info.size;
        break;
    }
    }
    if(a.rc==ES_IO || a.rc==ES_LIMIT) {
        const efs_diag *d=&s->disk->diag;
        a.reason=d->reason; a.draft_retained=d->draft_retained; a.must_remount=d->must_remount;
        a.required=d->required; a.available=d->available; a.target_generation=d->target_generation;
    }
    return a;
}
