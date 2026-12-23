/* Replay R4's guard fixtures (guard_fixture.S): one image per set, each
   argument a mode. Output lines start "GUARD ". */
#include "native_user.h"

void guard_cpuid(uint32_t leaf,uint32_t out[4]);
uint32_t guard_hidden_mov(void);
void guard_hidden_jump(uint32_t out[4]);
void guard_rf_escape(uint32_t out[4]), guard_ss_escape(uint32_t out[4]);
uint32_t guard_rdrand(void), guard_rdseed(void), guard_xbegin(void);
uint64_t guard_xgetbv(uint32_t index);
uint64_t guard_rdpid(void);

static void say(const char *s) {
    unsigned n=0;
    while(s[n]) ++n;
    if(!en_write(s,n)) en_exit(11);
}
static __attribute__((unused)) void hex(uint32_t v) {
    char text[8];
    for(unsigned i=0;i<8;i++) text[i]="0123456789abcdef"[(v>>(28-4*i))&15];
    en_write(text,8);
}
static __attribute__((unused)) int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static __attribute__((unused)) void vendor(const uint32_t r[4]) {
    char v[12];
    const uint32_t order[3]={r[1],r[3],r[2]};
    for(unsigned i=0;i<12;i++) v[i]=(char)(order[i/4]>>(8*(i%4)));
    en_write(v,12);
}
#if GUARD_SET == 1 || GUARD_SET == 4
static void leaves(void) {
    static const uint32_t list[]={0,1,7,0xd,0x80000000u,0x80000001u,0x40000000u,0xb};
    uint32_t r[4];
    guard_cpuid(0,r);
    say("GUARD CPUID vendor="); vendor(r); say("\n");
    for(unsigned i=0;i<sizeof(list)/sizeof(*list);i++) {
        guard_cpuid(list[i],r);
        say("GUARD CPUID "); hex(list[i]);
        for(unsigned k=0;k<4;k++) { say(" "); hex(r[k]); }
        say("\n");
    }
}
#endif
_Noreturn void en_entry(uint64_t record) {
    gu_startup startup;
    if(!en_startup(record,&startup)) en_exit(10);
    const volatile uint64_t *argv=(const volatile uint64_t *)(uintptr_t)startup.argv;
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        if(!arg) continue;
#if GUARD_SET == 1 || GUARD_SET == 4
        if(same(arg,"cpuid")) leaves();
#endif
#if GUARD_SET == 1
        if(same(arg,"hidden")) {
            say("GUARD HIDDEN MOV "); hex(guard_hidden_mov()); say("\n");
            uint32_t r[4];
            guard_hidden_jump(r);
            say("GUARD HIDDEN JUMP vendor="); vendor(r); say("\n");
        }
        /* Leaf 1 EBX tells the answers apart: the virtual profile reports
           one logical processor (bit 16), which the CPU's own leaf need not. */
        if(same(arg,"rf-escape") || same(arg,"ss-escape")) {
            uint32_t r[4], v[4];
            if(arg[0]=='r') guard_rf_escape(r); else guard_ss_escape(r);
            guard_cpuid(1,v);
            say("GUARD ESCAPE "); say(arg); say(r[1]==v[1]?" trapped ":" escaped ");
            hex(r[1]); say("\n");
        }
#endif
#if GUARD_SET == 2
        if(same(arg,"xgetbv0")) {
            const uint64_t v=guard_xgetbv(0);
            say("GUARD XGETBV0 "); hex((uint32_t)(v>>32)); hex((uint32_t)v); say("\n");
        }
        if(same(arg,"xgetbv1")) { say("GUARD XGETBV1 RAN "); hex((uint32_t)guard_xgetbv(1)); say("\n"); }
        if(same(arg,"rdrand")) { say("GUARD RDRAND RAN "); hex(guard_rdrand()); say("\n"); }
        if(same(arg,"rdseed")) { say("GUARD RDSEED RAN "); hex(guard_rdseed()); say("\n"); }
#endif
#if GUARD_SET == 6
        if(same(arg,"rdrand")) { say("GUARD RDRAND RAN "); hex(guard_rdrand()); say("\n"); }
#endif
#if GUARD_SET == 3
        if(same(arg,"xbegin")) { say("GUARD XBEGIN RAN "); hex(guard_xbegin()); say("\n"); }
        if(same(arg,"rdpid")) { say("GUARD RDPID RAN "); hex((uint32_t)guard_rdpid()); say("\n"); }
#endif
    }
    say("GUARD DONE\n");
    en_exit(0);
}
