#include "native_user.h"

static void say(const char *s) {
    unsigned n=0;
    while(s[n]) ++n;
    if(!en_write(s,n)) en_exit(11);
}
static void number(uint64_t v) {
    char text[24];
    unsigned at=sizeof(text);
    do { text[--at]=(char)('0'+v%10); v/=10; } while(v);
    en_write(text+at,sizeof(text)-at);
}
static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static const char *cap_name(uint64_t kind) {
    switch(kind) {
        case GU_CAP_CONSOLE: return "console";
        case GU_CAP_INPUT: return "input";
        case GU_CAP_CLOCK: return "clock";
        case GU_CAP_RANDOM: return "random";
        case GU_CAP_FILE_READ: return "file";
    }
    return "unknown";
}
static void probe_memory(void) {
    unsigned char *first=en_map(GU_ANON_LOW,EN_PAGE);
    unsigned char *second=first?en_map(GU_ANON_LOW+EN_PAGE,EN_PAGE):0;
    if(first) first[0]=1;
    if(second) second[0]=2;
    say("\nLAUNCH MAP ");
    say(first && second?"OK":"DENIED");
    if(first) en_unmap(first,EN_PAGE);
    if(second) en_unmap(second,EN_PAGE);
}
static void probe_file(uint64_t handle) {
    char text[GU_ARG_BYTES_MAX+1];
    size_t got=0;
    say("\nLAUNCH FILE ");
    if(en_cap_read(handle,0,text,sizeof(text)-1,&got)) {
        for(size_t i=0;i<got;i++) if(text[i]=='\n' || text[i]=='\r') text[i]='.';
        text[got]=0;
        say(text);
    } else say("DENIED");
}
_Noreturn void en_entry(void) {
    uint64_t record;
    __asm__ volatile("movq %%rdi,%0":"=r"(record));
    gu_startup startup;
    if(!en_startup(record,&startup)) { say("LAUNCH STARTUP REFUSED\n"); en_exit(10); }
    const volatile uint64_t *argv=(const volatile uint64_t *)(uintptr_t)startup.argv;
    say("LAUNCH ARGS ");
    number(startup.argc);
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        say(" ");
        if(arg) { unsigned n=0; while(arg[n] && n<=GU_ARG_BYTES_MAX) ++n; en_write(arg,n); }
        else say("(null)");
    }
    say("\nLAUNCH TIME ");
    number(startup.time_ms);
    say(" MEMORY ");
    number(startup.memory_bytes);
    say("\nLAUNCH CAPS");
    {
        const volatile gu_cap *caps=(const volatile gu_cap *)(uintptr_t)startup.caps;
        for(unsigned i=0;i<startup.ncaps;i++) { say(" "); say(cap_name(caps[i].kind)); }
        if(!startup.ncaps) say(" none");
    }
    uint64_t handle=0, file=0;
    say("\nLAUNCH CLOCK ");
    if(!en_cap(&startup,GU_CAP_CLOCK,&handle)) say("DENIED");
    else {
        gu_time now;
        say(en_clock(GU_CLOCK_MONOTONIC,&now)?"OK":"DENIED");
    }
    say("\nLAUNCH INPUT ");
    say(en_cap(&startup,GU_CAP_INPUT,&handle)?"OK":"DENIED");
    say("\nLAUNCH RANDOM ");
    if(!en_cap(&startup,GU_CAP_RANDOM,&handle)) say("DENIED");
    else {
        unsigned char bytes[8];
        say(en_random(bytes,sizeof(bytes))?"OK":"DENIED");
    }
    if(en_cap(&startup,GU_CAP_FILE_READ,&file)) probe_file(file);
    else say("\nLAUNCH FILE DENIED");
    unsigned status=startup.argc<255?(unsigned)startup.argc:255;
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        if(!arg) continue;
        if(same(arg,"fault")) __asm__ volatile("ud2");
        if(same(arg,"spin")) for(;;) __asm__ volatile("pause");
        if(same(arg,"oom")) status=7;
        if(same(arg,"force-clock")) {
            gu_time now;
            say("\nLAUNCH FORCE CLOCK ");
            say(en_clock(GU_CLOCK_MONOTONIC,&now)?"ALLOWED":"REFUSED");
        }
        if(same(arg,"force-input")) {
            char line[GU_LINE_BYTES];
            say("\nLAUNCH FORCE INPUT ");
            say(en_line(line,GU_PROMPT_C)>=0?"ALLOWED":"REFUSED");
        }
        if(same(arg,"force-storage")) {
            ei_request q;
            ei_reply r;
            unsigned char *q_bytes=(unsigned char *)&q;
            for(size_t j=0;j<sizeof(q);j++) q_bytes[j]=0;
            q.op=EI_STAT;
            const char *path="/work/native.elf";
            for(unsigned j=0;j<EI_PATH && path[j];j++) q.path[j]=path[j];
            say("\nLAUNCH FORCE STORAGE ");
            say(en_storage(&q,&r) && r.rc==11?"DENIED":"UNEXPECTED");
        }
    }
    probe_memory();
    say("\nLAUNCH EXIT ");
    number(status);
    say("\n");
    en_exit(status);
}
