#include "efs_worker_demo.h"
static void path(char *to,const char *from) { do { *to++=*from; } while(*from++); }
unsigned ew_byte(uint64_t i) { return (unsigned)((i*17+(i>>8)+9)&255); }
int ew_demo(ew_request *q,ew_exchange exchange,void *ctx,unsigned interrupt,uint64_t *draft) {
    q->op=EW_BEGIN; q->n=0;
    ew_reply a=exchange(ctx,q);
    if(a.rc || !a.token) return 1;
    *draft=q->txn=a.token;
    q->op=EW_OPEN; path(q->path,"/system/keep.bin");
    if(exchange(ctx,q).rc!=ES_DENIED) return 2;
    q->op=EW_CREATE; q->arg=ES_FILE; path(q->path,"/work/checkpoint");
    if(exchange(ctx,q).rc) return 3;
    q->op=EW_OPEN;
    a=exchange(ctx,q);
    if(a.rc || !a.token) return 4;
    q->object=a.token;
    q->op=EW_STREAM; q->arg=EWD_SIZE;
    if(exchange(ctx,q).rc) return 5;
    for(uint64_t i=0;i<EWD_SIZE;) {
        q->op=EW_PUSH; q->n=(unsigned)(EWD_SIZE-i);
        if(q->n>4093) q->n=4093;
        for(unsigned j=0;j<q->n;j++) q->data[j]=(uint8_t)ew_byte(i+j);
        if(exchange(ctx,q).rc) return 6;
        i+=q->n;
        if(interrupt && i>=12279) return 0; /* host then kills this worker */
    }
    q->op=EW_FINISH; q->n=0;
    if(exchange(ctx,q).rc) return 7;
    q->op=EW_STAT; a=exchange(ctx,q);
    if(a.rc || a.value!=EWD_SIZE) return 8;
    q->op=EW_PUBLISH;
    if(exchange(ctx,q).rc!=ES_DENIED) return 9;
    q->op=EW_SEAL;
    if(exchange(ctx,q).rc) return 10;
    q->op=EW_CREATE; q->arg=ES_FILE; path(q->path,"/work/late");
    if(exchange(ctx,q).rc!=ES_DENIED) return 11;
    return 0;
}
