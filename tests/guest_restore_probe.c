#include "../guest/native_user.h"
#include "../guest/conversation.h"

#define SAY(s) ((void)en_write((s),sizeof(s)-1))

static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}

_Noreturn void en_entry(uint64_t record) {
    gu_startup start;
    uint64_t handle;
    if(!en_startup(record,&start) || start.argc<2) en_exit(1);
    const char *const *argv=(const char *const *)(uintptr_t)start.argv;
    if(same(argv[1],"read")) {
        char result[32];
        size_t n=0;
        if(!en_cap(&start,GU_CAP_FILE_READ,&handle) ||
           !en_cap_read(handle,0,result,sizeof(result),&n)) en_exit(2);
        SAY("L5 file:");
        (void)en_write(result,n);
        SAY("\n");
        en_exit(0);
    }
    if(start.argc!=3) en_exit(3);
    uint64_t grant, conversation=0;
    if(en_cap(&start,GU_CAP_CONVERSATION,&grant)) {
        volatile gu_mail *m=(volatile gu_mail *)(uintptr_t)GU_MAIL;
        static const char name[]="colleague";
        for(unsigned i=0;i<sizeof(name)-1;i++) m->q.bytes[i]=(unsigned char)name[i];
        m->q.n=sizeof(name)-1;
        conversation=en_call(GU_CONVERSATION_OPEN,0,0,0);
        if(conversation==GU_CONVERSATION_ERROR) en_exit(4);
    }
    if(!en_cap(&start,GU_CAP_FILE_WRITE,&handle)) {
        if(en_call(GU_PUBLISH_DRAFT,0,0,0)!=GU_PUBLISH_DENIED) en_exit(5);
        SAY("L5 denied\n");
        en_exit(0);
    }
    if(same(argv[1],"hold")) {
        if(!conversation) en_exit(8);
        SAY("L5 ready for revocation\n");
        uint64_t after=0;
        for(;;) {
            const uint64_t found=en_call(GU_CONVERSATION_READ,conversation,after,100);
            if(found==GU_CONVERSATION_ERROR) en_exit(9);
            if(!found) continue;
            after=found;
            volatile gu_mail *m=(volatile gu_mail *)(uintptr_t)GU_MAIL;
            static const char go[]="go-publish";
            unsigned match=m->q.n==sizeof(gu_conversation_entry)+sizeof(go)-1;
            for(unsigned i=0;match && i<sizeof(go)-1;i++)
                match=m->q.bytes[sizeof(gu_conversation_entry)+i]==(unsigned char)go[i];
            if(match) break;
        }
    }
    size_t n=0;
    while(argv[2][n]) ++n;
    if(!en_cap_write(handle,0,argv[2],n,0)) en_exit(6);
    switch(en_call(GU_PUBLISH_DRAFT,0,0,0)) {
    case GU_PUBLISH_DONE: SAY("L5 published\n"); break;
    case GU_PUBLISH_PENDING: SAY("L5 pending\n"); break;
    case GU_PUBLISH_REFUSED: SAY("L5 refused\n"); break;
    default: SAY("L5 unexpected\n"); en_exit(7);
    }
    en_exit(0);
}
