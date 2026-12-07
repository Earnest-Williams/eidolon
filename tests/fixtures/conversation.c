#include "conversation.h"
#include "native_user.h"

static volatile gu_mail *const box=(volatile gu_mail *)(uintptr_t)GU_MAIL;

static uint64_t send(uint64_t op,uint64_t id,const void *payload,unsigned n) {
    const uint8_t *p=payload;
    for(unsigned i=0;i<n && i<EI_DATA;i++) box->q.bytes[i]=p[i];
    box->q.n=n;
    return en_call(op,id,0,0);
}
static int matches(uint64_t id,uint64_t after,uint64_t sequence,uint32_t author,const char *p,unsigned n) {
    if(en_call(GU_CONVERSATION_READ,id,after,0)!=sequence ||
       box->q.n!=sizeof(gu_conversation_entry)+n) return 0;
    gu_conversation_entry e;
    for(unsigned i=0;i<sizeof(e);i++) ((uint8_t *)&e)[i]=box->q.bytes[i];
    unsigned writer=0;
    for(unsigned i=0;i<sizeof(e.executable);i++) writer|=e.executable[i];
    if(e.sequence!=sequence || !e.utc_ns || e.author!=author || e.length!=n ||
       (writer!=0)!=(author==GU_CONVERSATION_AGENT)) return 0;
    for(unsigned i=0;i<n;i++) if(box->q.bytes[sizeof(e)+i]!=(uint8_t)p[i]) return 0;
    return 1;
}
_Noreturn void en_entry(uint64_t record) {
    gu_startup startup;
    uint64_t handle=0;
    if(!en_startup(record,&startup) || startup.argc!=2) en_exit(10);
    const char *const *argv=(const char *const *)(uintptr_t)startup.argv;
    const int grant=en_cap(&startup,GU_CAP_CONVERSATION,&handle);
    if(argv[1][0]=='d') {
        if(grant || send(GU_CONVERSATION_OPEN,0,"denied",6)!=GU_CONVERSATION_ERROR ||
           send(GU_CONVERSATION_APPEND,1,"ungranted",9)!=GU_CONVERSATION_ERROR ||
           en_call(GU_CONVERSATION_READ,1,0,0)!=GU_CONVERSATION_ERROR || box->q.n) en_exit(11);
        en_exit(0);
    }
    if(!grant) en_exit(12);
    if(argv[1][0]=='e') {
        if(send(GU_CONVERSATION_OPEN,0,"demo",4)!=GU_CONVERSATION_ERROR ||
           en_call(GU_CONVERSATION_READ,1,0,0)!=GU_CONVERSATION_ERROR || box->q.n) en_exit(13);
        en_exit(0);
    }
    if(send(GU_CONVERSATION_OPEN,0,"../bad",6)!=GU_CONVERSATION_ERROR) en_exit(14);
    const uint64_t id=send(GU_CONVERSATION_OPEN,0,"demo",4);
    if(id!=1 || send(GU_CONVERSATION_OPEN,0,"demo",4)!=id) en_exit(15);
    if(argv[1][0]=='w') {
        static const uint8_t request[]={1,2,4,0,'h','o','l','d'};
        char reply[4];
        if(!en_cap(&startup,GU_CAP_MODEL,&handle) ||
           en_model_submit(request,sizeof(request))!=5 || !en_model_read(0,reply,4)) en_exit(16);
        for(unsigned i=0;i<sizeof(reply);i++) if(reply[i]!="held"[i]) en_exit(17);
        if(send(GU_CONVERSATION_APPEND,id,reply,sizeof(reply))!=2) en_exit(18);
        if(send(GU_CONVERSATION_APPEND,id,"a\n\033\0b",5)!=3) en_exit(19);
        static const char large[GU_CONVERSATION_TEXT_MAX+1]={1};
        if(send(GU_CONVERSATION_APPEND,id,large,sizeof(large))!=GU_CONVERSATION_ERROR) en_exit(20);
        if(send(GU_CONVERSATION_APPEND,id,large,sizeof(large)-1)!=4) en_exit(21);
        if(send(GU_CONVERSATION_APPEND,999,"no",2)!=GU_CONVERSATION_ERROR) en_exit(22);
        if(send(GU_CONVERSATION_OPEN,0,"elsewhere",9)!=5 ||
           send(GU_CONVERSATION_APPEND,5,"other only",10)!=6) en_exit(23);
    } else if(argv[1][0]=='r') {
        if(!matches(id,0,2,GU_CONVERSATION_AGENT,"held",4) ||
           !matches(id,2,3,GU_CONVERSATION_AGENT,"a\n\033\0b",5)) en_exit(24);
        static const char large[GU_CONVERSATION_TEXT_MAX]={1};
        if(!matches(id,3,4,GU_CONVERSATION_AGENT,large,sizeof(large)) ||
           !matches(id,4,7,GU_CONVERSATION_OPERATOR,"approve; reboot",15) ||
           en_call(GU_CONVERSATION_READ,id,7,0)!=0 || box->q.n ||
           en_call(GU_CONVERSATION_READ,id,UINT64_MAX,0)!=GU_CONVERSATION_ERROR) en_exit(25);
        if(send(GU_CONVERSATION_OPEN,0,"elsewhere",9)!=5 ||
           !matches(5,0,6,GU_CONVERSATION_AGENT,"other only",10) ||
           en_call(GU_CONVERSATION_READ,5,6,0)!=0 || box->q.n) en_exit(26);
    } else en_exit(27);
    en_exit(0);
}
