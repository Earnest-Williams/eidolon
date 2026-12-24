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
uint64_t step_pushf(void), step_pushf_clean(void), step_popf(uint64_t), step_straddle(void);
uint64_t step_pushf_straddle(void);
void step_iret_null_ss(void), step_int1(void);
uint32_t step_cpuid(uint32_t), step_iret(void), step_split(void), step_movss_reg(void);
void step_movss_cpuid(void), step_movss_nop(void), step_tf(void);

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
#if GUARD_SET == 5 || GUARD_SET == 7
/* R4.4: two threads that work at once where they can. */
static uint32_t thread_result[2];
static uint32_t thread_work(uint32_t i) {
#if GUARD_SET == 7
    return step_cpuid(0)+i; /* on a stepped page */
#else
    return 0x756e6547u+i;
#endif
}
static uint32_t thread_started;
static void thread_body(uint64_t i) {
    /* Both at once where the kernel lets them: each waits for the other. */
    __atomic_add_fetch(&thread_started,1u,__ATOMIC_ACQ_REL);
    while(__atomic_load_n(&thread_started,__ATOMIC_ACQUIRE)<2) __asm__ volatile("pause");
    uint32_t x=0;
    for(unsigned k=0;k<400;k++) x=thread_work((uint32_t)i)^(x>>1);
    __atomic_store_n(&thread_result[i],x|1u,__ATOMIC_RELEASE);
}
static void threads(void) {
    if(!en_thread_start(thread_body,0) || !en_thread_start(thread_body,1)) { say("GUARD THREADS REFUSED\n"); return; }
    while(!__atomic_load_n(&thread_result[0],__ATOMIC_ACQUIRE) ||
          !__atomic_load_n(&thread_result[1],__ATOMIC_ACQUIRE)) __asm__ volatile("pause");
    say("GUARD THREADS "); hex(thread_result[0]); say(" "); hex(thread_result[1]); say("\n");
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
#if GUARD_SET == 5 || GUARD_SET == 7
        if(same(arg,"threads")) threads();
#endif
#if GUARD_SET == 7
        if(same(arg,"cpuid")) { say("GUARD STEP CPUID "); hex(step_cpuid(0)); say("\n"); }
        if(same(arg,"pushf")) {
            say("GUARD STEP PUSHF stepped="); hex((uint32_t)step_pushf());
            say(" clean="); hex((uint32_t)step_pushf_clean()); say("\n");
        }
        if(same(arg,"popf")) {
            say("GUARD STEP POPF "); hex((uint32_t)step_popf(0x8d5)); say(" "); hex((uint32_t)step_popf(0x202));
            say("\n");
        }
        if(same(arg,"iret")) { say("GUARD STEP IRET "); hex(step_iret()); say("\n"); }
        if(same(arg,"split")) { say("GUARD STEP SPLIT "); hex(step_split()); say("\n"); }
        if(same(arg,"straddle")) {
            const uint64_t v=step_straddle();
            say("GUARD STEP STRADDLE "); hex((uint32_t)(v>>32)); hex((uint32_t)v); say("\n");
        }
        if(same(arg,"movss-nop")) { step_movss_nop(); say("GUARD STEP MOVSS NOP\n"); }
        if(same(arg,"movss-cpuid")) { step_movss_cpuid(); say("GUARD STEP MOVSS CPUID\n"); }
        if(same(arg,"movss-reg")) { say("GUARD STEP MOVSS REG "); hex(step_movss_reg()); say("\n"); }
        if(same(arg,"tf")) { step_tf(); say("GUARD STEP TF RAN ON\n"); }
        if(same(arg,"int1")) { step_int1(); say("GUARD STEP INT1 RAN\n"); }
        if(same(arg,"iret-null-ss")) { step_iret_null_ss(); say("GUARD STEP IRET NULL SS RAN\n"); }
        if(same(arg,"pushf-straddle")) {
            say("GUARD STEP PUSHF STRADDLE "); hex((uint32_t)step_pushf_straddle()); say("\n");
        }
        if(same(arg,"write-text")) {
            /* Code is never writable: this ends the program (#PF). */
            *(volatile uint8_t *)(uintptr_t)&step_cpuid=0xc3;
            say("GUARD STEP TEXT WRITTEN\n");
        }
        if(same(arg,"exec-data")) {
            /* Mapped memory is never executable: this ends it too. */
            uint8_t *p=en_map(GU_ANON_LOW,4096);
            if(!p) say("GUARD STEP MAP REFUSED\n");
            else { p[0]=0xc3; ((void (*)(void))(uintptr_t)p)(); say("GUARD STEP DATA RAN\n"); }
        }
#endif
#if GUARD_SET == 3
        if(same(arg,"xbegin")) { say("GUARD XBEGIN RAN "); hex(guard_xbegin()); say("\n"); }
        if(same(arg,"rdpid")) { say("GUARD RDPID RAN "); hex((uint32_t)guard_rdpid()); say("\n"); }
#endif
    }
    say("GUARD DONE\n");
    en_exit(0);
}
