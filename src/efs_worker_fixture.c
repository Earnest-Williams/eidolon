#include "efs_service_internal.h"
#include "efs_worker_demo.h"
#include "serial.h"
#include "handoff.h"

static efs fs;
static efs_service svc;
#if EIDOLON_FS_OP!=5
static ew_request q;
#endif
static uint8_t bytes[EFS_BLOCK];
static _Noreturn void fail(unsigned result) {
    serial_write("EIDOLON_FS_FAIL worker rc="); serial_hex_width(result,4); serial_write("\n");
    eidolon_park();
}
#if EIDOLON_FS_OP!=5
static ew_reply dispatch(void *ctx,const ew_request *r) { return ew_dispatch(ctx,9,r); }
#endif
#if EIDOLON_FS_OP==6
static int cut(void *ctx) {
    (void)ctx;
    serial_write("EIDOLON_FS_CUT stage=pre-publication\n");
    eidolon_park();
}
#endif
void efs_fixture(efs_device disk,const uint8_t id[16]) {
    if(efs_mount_expected(&fs,disk,id)) fail(1);
    es_bind(&svc,&fs);
    if(es_grant(&svc,9,"/work",ES_STAGE_DISK)) fail(2);
#if EIDOLON_FS_OP!=5
    if(efs_generation(&fs)!=1) fail(3);
    uint64_t tx=0;
    unsigned rc=ew_demo(&q,dispatch,&svc,0,&tx);
    if(rc) fail(20+rc);
    size_t n;
    if(efs_read(&fs,0,"/work/checkpoint",0,bytes,1,&n)!=EFS_MISSING) fail(4);
    if(es_publish(&svc,9,(es_transaction){tx},
#if EIDOLON_FS_OP==6
                  cut,
#else
                  0,
#endif
                  0)) fail(5);
#endif
    unsigned gen=(unsigned)efs_generation(&fs);
    es_version v={0};
    es_object file={0};
    if(es_version_open(&svc,9,0,&v)) fail(6);
    int rc0=es_open(&svc,9,(es_transaction){0},v,"/work/checkpoint",&file);
    if(gen==1) {
        if(rc0!=ES_MISSING) fail(7);
    } else if(gen==2) {
        es_info info;
        if(rc0 || es_stat(&svc,9,file,&info) || info.size!=EWD_SIZE) fail(8);
        for(uint64_t i=0;i<EWD_SIZE;) {
            size_t n;
            if(es_read(&svc,9,file,i,bytes,sizeof(bytes),&n) ||
               n!=(EWD_SIZE-i<EFS_BLOCK?EWD_SIZE-i:EFS_BLOCK)) fail(9);
            for(unsigned j=0;j<n;j++) if(bytes[j]!=ew_byte(i+j)) fail(10);
            i+=n;
        }
    } else fail(11);
    serial_write("EIDOLON_FS_VERIFIED gen="); serial_hex_width(gen,4); serial_write("\n");
}
