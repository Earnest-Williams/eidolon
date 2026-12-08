#include "../guest/native_user.h"

static unsigned char patch[GU_TOOL_PATCH_MAX], log_bytes[GU_TOOL_LOG_MAX];

static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}

static unsigned number(const char *s) {
    unsigned n=0;
    for(;*s>='0' && *s<='9';s++) n=n*10+(unsigned)(*s-'0');
    return *s?0:n;
}

static int has(const char *s,size_t n) {
    for(size_t i=0;i+n<=sizeof(log_bytes);i++) {
        size_t at=0;
        while(at<n && log_bytes[i+at]==(unsigned char)s[at]) ++at;
        if(at==n) return 1;
    }
    return 0;
}

#define SAY(s) ((void)en_write((s),sizeof(s)-1))

_Noreturn void en_entry(uint64_t record) {
    gu_startup start;
    if(!en_startup(record,&start) || start.argc!=5) en_exit(1);
    const char *const *a=(const char *const *)(uintptr_t)start.argv;
    const unsigned kind=same(a[1],"boot")?GU_TOOL_BOOT:GU_TOOL_LUB_TEST;
    size_t patch_size=0, got=0;
    uint64_t handle=0;
    if(en_cap(&start,GU_CAP_FILE_READ,&handle)) {
        do {
            unsigned char extra;
            const size_t n=sizeof(patch)-patch_size;
            if(!en_cap_read(handle,patch_size,n?patch+patch_size:&extra,n>EI_DATA?EI_DATA:n?n:1,&got) ||
               (!n && got)) en_exit(2);
            patch_size+=got;
        } while(got);
    }
    const uint64_t id=en_tool_submit(kind,a[2],a[3],number(a[4]),patch,patch_size);
    if(!id) { SAY("L4 denied\n"); en_exit(0); }
    SAY("L4 submitted\n");
    size_t length=0;
    unsigned status;
    do {
        const size_t remaining=sizeof(log_bytes)-length;
        status=en_tool_read(id,length,log_bytes+length,remaining>997?997:remaining,&got);
        length+=got;
    } while(status==GU_TOOL_PENDING || got);
    en_tool_close(id);
    switch(status) {
    case GU_TOOL_OK: SAY("L4 ok\n"); break;
    case GU_TOOL_FAILED: SAY("L4 failed\n"); break;
    case GU_TOOL_TIMEOUT: SAY("L4 timeout\n"); break;
    case GU_TOOL_NOT_OFFERED: SAY("L4 not-offered\n"); break;
    default: SAY("L4 unexpected\n"); break;
    }
    if(has("exit=23",7)) SAY("L4 exit-23\n");
    if(has("stage2 and stage3 are byte-identical",sizeof("stage2 and stage3 are byte-identical")-1)) SAY("L4 fixed-point transcript\n");
    if(has("EIDOLON_KERNEL_OK",17) && has("EIDOLON_PCI_DONE",16)) SAY("L4 serial transcript\n");
    if(has("transcript truncated",20)) SAY("L4 bounded transcript\n");
    SAY("L4 done\n");
    en_exit(0);
}
