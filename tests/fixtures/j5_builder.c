#include "build_handoff.h"
#include "native_user.h"
#include "hash.h"

static uint8_t buffer[1024*1024];

static size_t read_file(uint64_t handle) {
    size_t off=0;
    while(off<sizeof(buffer)) {
        const size_t n=sizeof(buffer)-off<EI_DATA?sizeof(buffer)-off:EI_DATA;
        size_t got=0;
        if(!en_cap_read(handle,off,buffer+off,n,&got)) en_exit(61);
        if(!got) return off;
        off+=got;
    }
    uint8_t tail;
    size_t got=0;
    if(!en_cap_read(handle,off,&tail,1,&got) || got) en_exit(62);
    return off;
}
static int stage(uint64_t operation,uint64_t handle,size_t offset,const uint8_t *p,size_t n) {
    volatile gu_mail *const m=(volatile gu_mail *)(uintptr_t)GU_MAIL;
    m->q.n=(uint32_t)n;
    for(size_t i=0;i<n;i++) m->q.bytes[i]=p[i];
    return en_call(operation,handle,offset,0)==1;
}
_Noreturn void en_entry(uint64_t record) {
    static const uint8_t log[]="C native handoff: stream declared artifact; checked EOF.\n";
    gu_startup start;
    uint64_t workspace=0;
    if(!en_startup(record,&start) || start.ncaps!=3 || !en_cap(&start,GU_CAP_HANDOFF,&workspace))
        en_exit(63);
    const gu_cap *caps=(const gu_cap *)(uintptr_t)start.caps;
    if(caps[0].kind!=GU_CAP_FILE_READ || caps[1].kind!=GU_CAP_FILE_READ ||
       en_write("no console\n",11) || en_cap_write(workspace,0,"direct",6,0))
        en_exit(64);

    uint8_t manifest[HANDOFF_MANIFEST_HEAD+sizeof(log)-1];
    size_t n=read_file(caps[1].handle);
    if(!n) en_exit(65);
    const uint8_t action=buffer[0];
    tw_hash(buffer,(unsigned)n,manifest+2*HANDOFF_SHA_BYTES);
    n=read_file(caps[0].handle);
    if(!n || !en_cap_close(caps[0].handle) || en_cap_close(caps[0].handle)) en_exit(66);
    tw_hash(buffer,(unsigned)n,manifest);
    for(unsigned i=0;i<HANDOFF_SHA_BYTES;i++) manifest[HANDOFF_SHA_BYTES+i]=manifest[i];
    for(unsigned i=0;i<sizeof(log)-1;i++) manifest[HANDOFF_MANIFEST_HEAD+i]=log[i];
    if(stage(GU_HANDOFF_APPEND,workspace,1,buffer,1) ||
       stage(GU_HANDOFF_APPEND,workspace+1,0,buffer,1))
        en_exit(67);
    for(size_t off=0;off<n;) {
        const size_t chunk=n-off<EI_DATA?n-off:EI_DATA;
        if(!stage(GU_HANDOFF_APPEND,workspace,off,buffer+off,chunk)) en_exit(68);
        off+=chunk;
    }
    if(action=='u') en_exit(0);
    if(action=='d') manifest[0]^=1;
    if(action=='i') manifest[HANDOFF_SHA_BYTES]^=1;
    if(!stage(GU_HANDOFF_SEAL,workspace,n,manifest,sizeof(manifest))) en_exit(69);
    if(stage(GU_HANDOFF_APPEND,workspace,n,buffer,1) ||
       stage(GU_HANDOFF_SEAL,workspace,n,manifest,sizeof(manifest)))
        en_exit(70);
    en_exit(action=='e'?1:0);
}
