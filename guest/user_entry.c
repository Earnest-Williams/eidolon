#include "guest_abi.h"

/* Freestanding position-independent C, linked with its own RX text/rodata. */
static gu_mail *const io=(gu_mail *)(uintptr_t)GU_MAIL;
static uint64_t ask(uint64_t op) {
    __asm__ volatile("int $0x80" : "+a"(op) : "D"((uint64_t)GU_PROMPT_C) : "memory", "cc");
    return op;
}
static void output(const char *s) {
    unsigned i=0;
    while(i<EI_DATA && s[i]) { io->q.bytes[i]=(unsigned char)s[i]; ++i; }
    io->q.n=i; ask(GU_OUTPUT);
}
static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static void copy_str(char *to,const char *from,unsigned n) {
    unsigned i=0;
    while(i+1<n && from[i]) { to[i]=from[i]; ++i; }
    to[i]=0;
}
static void number(uint64_t n) {
    char val[24]; unsigned at=sizeof(val)-1; val[at]=0;
    do { val[--at]=(char)('0'+n%10); n/=10; } while(n);
    output(val+at);
}
static int path_copy(char out[EI_PATH],const char *src) {
    unsigned n=0;
    while(n<EI_PATH && src[n]) ++n;
    if(n==EI_PATH) { output("path too long\n"); return 0; }
    copy_str(out,src,EI_PATH);
    return 1;
}
static void storage(unsigned op,const char *path,const char *bytes) {
    io->q.op=op; io->q.n=0; io->q.offset=0;
    if(!path_copy(io->q.path,path)) return;
    if(bytes) {
        unsigned i=0;
        while(i<EI_DATA && bytes[i]) { io->q.bytes[i]=(unsigned char)bytes[i]; ++i; }
        io->q.n=i;
    }
    ask(GU_SERVICE);
    if(io->a.rc) { uint64_t rc=(unsigned)io->a.rc; output("storage error "); number(rc); output("\n"); return; }
    if(op==EI_STAT || op==EI_GENERATION) {
        uint64_t n=io->a.value; output(op==EI_STAT?"size ":"generation "); number(n); output("\n");
    } else output("ok\n");
}
__attribute__((section(".text.gu_entry"), noreturn))
void gu_entry(void) {
    output("eid C worker (Luau not loaded)\n");
    while(1) {
        output("eid-c> ");
        uint64_t n=ask(GU_LINE);
        if(n>=GU_LINE_BYTES) continue;
        char line[GU_LINE_BYTES];
        copy_str(line,(const char *)io->q.bytes,sizeof(line));
        char *args=line;
        while(*args && *args!=' ') ++args;
        if(*args) *args++=0;
        while(*args==' ') ++args;
        if(same(line,"begin")) storage(EI_BEGIN,"",0);
        else if(same(line,"seal")) storage(EI_SEAL,"",0);
        else if(same(line,"discard")) storage(EI_DISCARD,"",0);
        else if(same(line,"generation")) storage(EI_GENERATION,"",0);
        else if(same(line,"stat")) storage(EI_STAT,args,0);
        else if(same(line,"mkdir")) storage(EI_MKDIR,args,0);
        else if(same(line,"write")) {
            char *bytes=args;
            while(*bytes && *bytes!=' ') ++bytes;
            if(*bytes) *bytes++=0;
            storage(EI_WRITE,args,bytes);
        } else if(same(line,"read")) {
            io->q.op=EI_READ; io->q.n=EI_DATA; io->q.offset=0;
            if(!path_copy(io->q.path,args)) continue;
            ask(GU_SERVICE);
            if(io->a.rc) { unsigned rc=(unsigned)io->a.rc; output("storage error "); number(rc); output("\n"); }
            else {
                unsigned size=io->a.n;
                if(size<=EI_DATA) {
                    for(unsigned i=0;i<size;i++) io->q.bytes[i]=io->a.bytes[i];
                    io->q.n=size; ask(GU_OUTPUT); output("\n");
                }
            }
        } else if(same(line,"publish")) storage(99,"",0);
        else if(same(line,"exit")) { ask(GU_EXIT); for(;;) __asm__("pause"); }
        else if(same(line,"burn")) for(;;) __asm__ volatile("pause");
        else if(same(line,"badop")) __asm__ volatile("ud2");
        else if(same(line,"guard")) {
            (void)*(volatile unsigned char *)(uintptr_t)(GU_STACK-4096);
        } else if(same(line,"supervisor")) {
            (void)*(volatile unsigned char *)(uintptr_t)0x1000;
        } else if(same(line,"codewrite")) {
            *(volatile unsigned char *)(uintptr_t)GU_CODE=0;
        } else if(same(line,"dataexec")) {
            __asm__ volatile("call *%0" :: "r"((uintptr_t)GU_MAIL) : "memory");
        } else if(same(line,"port")) {
            __asm__ volatile("inb $0x80,%%al" ::: "rax");
        } else if(same(line,"fastcall")) {
            __asm__ volatile("syscall" ::: "rcx","r11","memory");
        } else if(same(line,"cpl")) {
            unsigned short cs;
            __asm__ volatile("mov %%cs,%0":"=r"(cs));
            output("cpl "); number(cs&3); output("\n");
        } else if(same(line,"help")) output("begin | write PATH TEXT | read PATH | stat PATH | mkdir PATH | seal | discard | generation | exit\n");
        else if(*line) output("unknown command\n");
    }
}
