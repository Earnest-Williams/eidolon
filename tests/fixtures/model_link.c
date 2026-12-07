#include "native_user.h"

static uint64_t ask(const char *text,unsigned n) {
    static unsigned char request[GU_MODEL_PROMPT_MAX];
    if(n>sizeof(request)-4) return 0;
    request[0]=1; request[1]=2; request[2]=(unsigned char)n; request[3]=(unsigned char)(n>>8);
    for(unsigned i=0;i<n;i++) request[i+4]=(unsigned char)text[i];
    return en_model_submit(request,n+4);
}

static int reply(const char *text,unsigned n) {
    char bytes[16];
    if(n>sizeof(bytes) || !en_model_read(0,bytes,n)) return 0;
    for(unsigned i=0;i<n;i++) if(bytes[i]!=text[i]) return 0;
    return 1;
}

_Noreturn void en_entry(uint64_t record) {
    gu_startup start;
    uint64_t handle=0;
    if(!en_startup(record,&start) || start.argc!=2) en_exit(101);
    const char *const *argv=(const char *const *)(uintptr_t)start.argv;
    const int has_model=en_cap(&start,GU_CAP_MODEL,&handle);
    if(argv[1][0]=='d')
        en_exit(!has_model && !en_call(GU_MODEL_AVAILABLE,0,0,0) && !ask("denied",6)?0:102);
    if(!has_model || !en_call(GU_MODEL_AVAILABLE,0,0,0)) en_exit(103);
    if(argv[1][0]=='t') en_exit(ask("timeout",7)?113:104);
    if(argv[1][0]=='s') en_exit(ask("slow",4)==8 && reply("patient",7)?0:112);
    if(argv[1][0]=='h') en_exit(ask("hold",4)==5 && reply("held",4)?0:114);
    if(argv[1][0]=='w') en_exit(ask("host-timeout",12)?125:107);
    if(argv[1][0]=='x') en_exit(ask("cancel",6)?126:108);
    if(argv[1][0]=='c') en_exit(ask("corrupt",7)?123:106);
    if(argv[1][0]=='r') en_exit(ask("recover",7)==10 && reply("recovered",9)?0:115);
    if(argv[1][0]=='l') {
        static const unsigned char request[]={3,1,5,0,'f','i','r','s','t',2,6,0,'s','e','c','o','n','d',
                                                 3,5,0,'l','a','r','g','e'};
        static unsigned char chunk[512];
        if(en_model_submit(request,sizeof(request))!=40961) en_exit(116);
        if(en_model_read(1,chunk,sizeof(chunk))) en_exit(117);
        for(unsigned i=0;i<40960;i+=sizeof(chunk)) {
            if(!en_model_read(i,chunk,sizeof(chunk))) en_exit(118);
            for(unsigned j=0;j<sizeof(chunk);j++) if(chunk[j]!="a~}\0"[j%4]) en_exit(119);
        }
        if(en_model_read(0,chunk,1)) en_exit(120);
        en_exit(0);
    }
    static char prompt[512];
    for(unsigned i=0;i<sizeof(prompt);i++) prompt[i]='m';
    if(ask("\xff",1)) en_exit(107);
    if(ask("refuse",6)) en_exit(108);
    static unsigned char exact[1024];
    if(ask(prompt,sizeof(prompt))!=1025) en_exit(121);
    if(!en_model_read(0,exact,sizeof(exact))) en_exit(122);
    if(exact[0]!='x' || exact[1]!=0 || exact[2]!=0xc3 || exact[3]!=0xa9) en_exit(109);
    for(unsigned i=4;i<sizeof(exact);i++) if(exact[i]!='q') en_exit(109);
    if(ask("empty",5)!=1) en_exit(110);
    if(ask("fifth",5)) en_exit(111);
    en_exit(0);
}
