#include "native_user.h"
#include "model_link.h"

static volatile gu_mail *const mail=(volatile gu_mail *)(uintptr_t)GU_MAIL;

static uint64_t ask(const char *text,unsigned n) {
    for(unsigned i=0;i<n;i++) mail->q.bytes[i]=(unsigned char)text[i];
    mail->q.n=n;
    return en_call(GU_MODEL_COMPLETE,0,0,0);
}

_Noreturn void en_entry(uint64_t record) {
    gu_startup start;
    uint64_t handle=0;
    if(!en_startup(record,&start) || start.argc!=2) en_exit(101);
    const char *const *argv=(const char *const *)(uintptr_t)start.argv;
    const int has_model=en_cap(&start,GU_CAP_MODEL,&handle);
    if(argv[1][0]=='d')
        en_exit(!has_model && !ask("denied",6)?0:102);
    if(!has_model) en_exit(103);
    if(argv[1][0]=='t') {
        (void)ask("timeout",7);
        en_exit(104);
    }
    if(argv[1][0]=='s') {
        /* The backend takes longer than this launch's whole time budget. */
        if(!ask("slow",4) || mail->q.n!=7 || mail->q.bytes[0]!='p' || mail->q.bytes[6]!='t') en_exit(112);
        en_exit(0);
    }
    if(argv[1][0]=='p')
        en_exit(!ask("poisoned",8)?0:105);
    static char prompt[GU_MODEL_PROMPT_MAX+1];
    if(ask("",0) || ask(prompt,sizeof(prompt))) en_exit(106);
    for(unsigned i=0;i<GU_MODEL_PROMPT_MAX;i++) prompt[i]='m';
    if(ask("\xff",1) || mail->q.n) en_exit(107);
    if(ask("refuse",6) || mail->q.n) en_exit(108);
    if(!ask(prompt,GU_MODEL_PROMPT_MAX) || mail->q.n!=GU_MODEL_REPLY_MAX ||
       mail->q.bytes[0]!='x' || mail->q.bytes[1]!=0 ||
       mail->q.bytes[2]!=0xc3 || mail->q.bytes[3]!=0xa9) en_exit(109);
    for(unsigned i=4;i<GU_MODEL_REPLY_MAX;i++)
        if(mail->q.bytes[i]!='q') en_exit(109);
    if(!ask("empty",5) || mail->q.n) en_exit(110);
    if(ask("fifth",5)) en_exit(111);
    en_exit(0);
}
