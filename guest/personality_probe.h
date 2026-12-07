#ifndef EID_PERSONALITY_PROBE_H
#define EID_PERSONALITY_PROBE_H
/* Test-build-only ABI calls. These are never part of the normal shell. */
#include "runtime.h"
#include <cstdint>
#include <cstdio>

static uint64_t probe_linux(uint64_t n,uint64_t a=0,uint64_t b=0,uint64_t c=0,
                            uint64_t d=0,uint64_t e=0,uint64_t f=0) {
    register uint64_t r10 __asm__("r10")=d;
    register uint64_t r8 __asm__("r8")=e;
    register uint64_t r9 __asm__("r9")=f;
    __asm__ volatile("syscall":"+a"(n):"D"(a),"S"(b),"d"(c),"r"(r10),"r"(r8),"r"(r9):"rcx","r11","memory");
    return n;
}
static bool probe_personality() {
    uint16_t cs;
    __asm__ volatile("mov %%cs,%0":"=r"(cs));
    constexpr auto neg=[](int n) { return uint64_t(-int64_t(n)); };
    if((cs&3)!=3 || probe_linux(0x12345678)!=neg(38) ||
       probe_linux(1,1,0xfee00000,1)!=neg(14) ||
       probe_linux(5,1,GU_PERSONALITY_EVENT)!=neg(14) ||
       probe_linux(5,1,GU_RT_WINDOW_BASE)!=neg(14)) return false;
    uint64_t limits[2]{};
    if(probe_linux(302,0,3,0,uintptr_t(limits)) || limits[0]!=GU_RUNTIME_STACK ||
       limits[1]!=GU_RUNTIME_STACK) return false;
    /* Verify the return convention also restores stack/segments and edits
       only the architectural syscall result/clobber registers. */
    uint64_t n=218,pc=0,rip=0,flags=0,after=0;
    __asm__ volatile("pushfq\n\tpopq %3\n\tleaq 1f(%%rip),%4\n\tsyscall\n1:\n\tmovq %%rcx,%1\n\tmovq %%r11,%2"
        :"+a"(n),"=&r"(pc),"=&r"(rip),"=&r"(flags),"=&r"(after)::"rcx","r11","memory");
    if(n!=1 || pc!=after || flags!=rip) {
        std::printf("return convention: %llx %llx %llx %llx %llx\n",
                    (unsigned long long)n,(unsigned long long)pc,(unsigned long long)after,
                    (unsigned long long)flags,(unsigned long long)rip);
        return false;
    }
    uint64_t p=probe_linux(9,0,4096,3,0x22,UINT64_MAX,0);
    if(p<GU_ANON_HIGH || p>GU_ANON_HIGH_END-4096 || p%4096) return false;
    auto *page=reinterpret_cast<volatile unsigned char *>(p);
    for(unsigned i=0;i<4096;i++) if(page[i]) return false;
    page[0]=0x29;
    if(probe_linux(10,p,4096,5)!=neg(22) ||
       probe_linux(11,p,4096) || probe_linux(1,1,p,1)!=neg(14)) return false;
    p=probe_linux(9,0,4096,3,0x22,UINT64_MAX,0);
    if(p!=uintptr_t(page) || page[0] || probe_linux(11,p,4096)) return false;
    std::puts("EIDOLON_PERSONALITY_PROBE CPL3 startup/return/abi/memory PASS");
    return true;
}
#endif
