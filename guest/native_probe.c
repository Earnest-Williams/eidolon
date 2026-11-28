#include "native_user.h"

static volatile unsigned launch_state;
static volatile unsigned image_cookie=54;

static unsigned count(const char *s) {
    unsigned n=0; while(s[n]) ++n; return n;
}
static void say(const char *s) {
    if(!en_write(s,count(s))) en_exit(1);
}
static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static void fail(void) {
    say("EIDOLON_NATIVE_PROBE_FAIL\n");
    en_exit(1);
}
static int service(unsigned op,const char *path,const char *data,unsigned n,ei_reply *r) {
    ei_request q={0};
    unsigned len=count(path);
    if(len>=EI_PATH || n>EI_DATA) return 0;
    q.op=op;
    q.n=n;
    for(unsigned i=0;i<len;i++) q.path[i]=path[i];
    if(data) for(unsigned i=0;i<n;i++) q.bytes[i]=(uint8_t)data[i];
    return en_storage(&q,r);
}
static int storage(unsigned op,const char *path,const char *data,unsigned n) {
    ei_reply r;
    if(!service(op,path,data,n,&r)) fail();
    if(r.rc) {
        say(r.rc==11?"DENIED\n":"storage refused\n");
        return 0;
    }
    if(op==EI_READ) {
        if(!en_write(r.bytes,r.n)) fail();
        say("\n");
    }
    return 1;
}
static void probe(void) {
    uint16_t cs;
    __asm__ volatile("mov %%cs,%0":"=r"(cs));
    if((cs&3)!=3 || launch_state++ || image_cookie!=54) fail();
    image_cookie=55;
    uint64_t addr=GU_ANON_LOW;
    volatile unsigned char *p=en_map(addr,2*EN_PAGE);
    if(!p || en_map(addr+EN_PAGE,2*EN_PAGE) || en_map(addr+1,EN_PAGE) ||
       en_map(GU_RT_WINDOW_END,EN_PAGE) || en_map(0x1000,EN_PAGE) ||
       en_call(GU_VM_QUERY,addr,2*EN_PAGE,GU_PERM_WRITE)!=1 ||
       en_call(GU_VM_QUERY,addr,1,GU_PERM_EXEC) ||
       en_call(GU_VM_QUERY,addr,3*EN_PAGE,0) ||
       en_call(GU_VM_QUERY,GU_PERSONALITY_CODE,1,GU_PERM_EXEC) ||
       en_call(GU_VM_QUERY,0x1000,1,0)) fail();
    for(unsigned i=0;i<2*EN_PAGE;i++) if(p[i]) fail();
    p[0]=0x54;
    p[2*EN_PAGE-1]=0x99;
    if(!en_unmap((void *)p,2*EN_PAGE) || en_call(GU_VM_QUERY,addr,1,0)) fail();
    p=en_map(addr,2*EN_PAGE);
    if(!p || p[0] || p[2*EN_PAGE-1] || !en_unmap((void *)p,2*EN_PAGE)) fail();
    en_jump recovery;
    uint32_t mxcsr;
    uint16_t x87;
    __asm__ volatile("stmxcsr %0; fnstcw %1":"=m"(mxcsr),"=m"(x87));
    if(en_write(0,1) || en_write("",GU_CONSOLE_BYTES+1) || en_storage(0,0) || en_line(0,GU_PROMPT_NATIVE_PROBE)!=-1)
        fail();
    volatile unsigned visited=0;
    int cause=en_setjmp(&recovery);
    if(!cause) { visited=54; en_longjmp(&recovery,0); }
    if(cause!=1 || visited!=54) fail();
    cause=en_setjmp(&recovery);
    if(!cause) {
        uint32_t mx_changed=mxcsr^0x2000;
        uint16_t x87_changed=(uint16_t)(x87^0x0400);
        __asm__ volatile("ldmxcsr %0; fldcw %1"::"m"(mx_changed),"m"(x87_changed):"memory");
        visited=55;
        en_longjmp(&recovery,17);
    }
    uint32_t mx_after;
    uint16_t x87_after;
    __asm__ volatile("stmxcsr %0; fnstcw %1":"=m"(mx_after),"=m"(x87_after));
    if(mx_after!=mxcsr || x87_after!=x87) fail();
    if(cause!=17 || visited!=55) fail();
    say("EIDOLON_NATIVE_ABI CPL3 entry, data reset, RW/NX memory and native recovery PASS\n");
}
static void budget_probe(void) {
    if(en_map(GU_ANON_LOW,GU_NATIVE_MAP_BATCH+EN_PAGE)) fail();
    for(uint64_t i=0;i<GU_NATIVE_MAP_BUDGET;i+=GU_NATIVE_MAP_BATCH) {
        void *p=en_map(GU_ANON_LOW,GU_NATIVE_MAP_BATCH);
        if(!p || !en_unmap(p,GU_NATIVE_MAP_BATCH)) fail();
    }
    if(en_map(GU_ANON_LOW,EN_PAGE)) fail();
    say("map budget exhausted as expected\n");
}
_Noreturn void en_entry(void) {
    probe();
    char text[GU_LINE_BYTES];
    for(;;) {
        say("native> ");
        int n=en_line(text,GU_PROMPT_NATIVE_PROBE);
        if(n<0) { if(n==-1) say("line too long\n"); continue; }
        char *arg=text;
        while(*arg && *arg!=' ') ++arg;
        if(*arg) *arg++=0;
        if(same(text,"save")) {
            if(!storage(EI_BEGIN,"",0,0) ||
               !storage(EI_WRITE,"native-result",arg,count(arg)) ||
               !storage(EI_SEAL,"",0,0)) fail();
            say("sealed; commit at the controller\n");
        } else if(same(text,"budget-probe")) {
            budget_probe();
        } else if(same(text,"map-probe")) {
            void *p=en_map(GU_RT_WINDOW_END-EN_PAGE,EN_PAGE);
            if(!p || !en_unmap(p,EN_PAGE)) fail();
            say("map budget reset\n");
        } else if(same(text,"read")) (void)storage(EI_READ,arg,0,EI_DATA);
        else if(same(text,"syscall-probe")) __asm__ volatile("syscall":::"rcx","r11","memory");
        else if(same(text,"fault-probe")) __asm__ volatile("ud2");
        else if(same(text,"timer-probe")) for(;;) __asm__ volatile("pause");
        else if(same(text,"fail")) en_exit(1);
        else if(same(text,"exit")) en_exit(0);
        else say("save TEXT | read PATH | exit\n");
    }
}
