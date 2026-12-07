/* All Linux syscall interpretation for the static Luau ELF lives here.
 * This code executes in its application's ring-3 sandbox. */
#include "runtime.h"
#include "guest_abi.h"

enum { PAGE=4096, DEBUG_SLOTS=24 };
#define FAIL(n) ((uint64_t)-(int64_t)(n))
typedef struct {
    gu_event e;
    uint64_t brk;
#if EIDOLON_RT_DEBUG
    uint64_t id[DEBUG_SLOTS];
    unsigned count[DEBUG_SLOTS],other;
#endif
} state;
_Static_assert(sizeof(state)<=PAGE,"personality event page");
#define IO ((volatile gu_mail *)(uintptr_t)GU_MAIL)
#define S ((volatile state *)(uintptr_t)GU_PERSONALITY_EVENT)
static uint64_t call(uint64_t op,uint64_t a,uint64_t b,uint64_t c) {
    __asm__ volatile("int $0x80":"+a"(op):"D"(a),"S"(b),"d"(c):"cc","memory");
    return op;
}
static __attribute__((noreturn)) void stop(uint64_t op,uint64_t status) {
    call(op,status,0,0);
    __builtin_trap(); /* exit/return never resume the handler */
}
static int access(uint64_t p,uint64_t n,unsigned perm) { return call(GU_VM_QUERY,p,n,perm)!=0; }
static uint64_t roundpage(uint64_t n) { return (n+PAGE-1)&~(uint64_t)(PAGE-1); }
static uint64_t get64(uint64_t p) {
    const volatile uint8_t *s=(const volatile uint8_t *)(uintptr_t)p;
    uint64_t r=0;
    for(unsigned i=0;i<8;i++) r|=(uint64_t)s[i]<<(8*i);
    return r;
}
static void put64(uint64_t p,uint64_t v) {
    volatile uint8_t *s=(volatile uint8_t *)(uintptr_t)p;
    for(unsigned i=0;i<8;i++) s[i]=(uint8_t)(v>>(8*i));
}
static uint64_t heap_brk(uint64_t end) {
    if(!S->brk) S->brk=GU_ANON_LOW;
    if(end<GU_ANON_LOW || end>GU_ANON_HIGH) return S->brk;
    uint64_t old=roundpage(S->brk),now=roundpage(end);
    if(now>old && !call(GU_VM_MAP,old,now-old,0)) return S->brk;
    if(now<old && !call(GU_VM_UNMAP,now,old-now,0)) return S->brk;
    return S->brk=end;
}
static uint64_t mmap_anon(const volatile struct frame *f) {
    uint64_t n=f->rsi;
    if(f->rdi || !n || n>GU_ANON_HIGH_END-GU_ANON_HIGH || f->rdx!=3 ||
       f->r10!=0x22 || f->r8!=UINT64_MAX || f->r9) return FAIL(22);
    n=roundpage(n);
    for(uint64_t p=GU_ANON_HIGH;p<=GU_ANON_HIGH_END-n;p+=PAGE)
        if(call(GU_VM_MAP,p,n,0)) return p;
    return FAIL(12);
}
static uint64_t stat_stdio(uint64_t fd,uint64_t dst) {
    if(fd>2) return FAIL(9);
    if(!access(dst,144,GU_PERM_WRITE)) return FAIL(14);
    volatile uint8_t *s=(volatile uint8_t *)(uintptr_t)dst;
    for(unsigned i=0;i<144;i++) s[i]=0;
    s[16]=1; s[24]=0x80; s[25]=0x21; s[57]=0x10;
    return 0;
}
static uint64_t console(uint64_t fd,uint64_t src,uint64_t n) {
    if(fd!=1 && fd!=2) return FAIL(9);
    if(n>GU_CONSOLE_BYTES) return FAIL(27);
    if(n && !access(src,n,0)) return FAIL(14);
    const volatile uint8_t *s=(const volatile uint8_t *)(uintptr_t)src;
    for(uint64_t at=0;at<n;) {
        unsigned k=n-at>EI_DATA?EI_DATA:(unsigned)(n-at);
        IO->q.n=k;
        for(unsigned i=0;i<k;i++) IO->q.bytes[i]=s[at+i];
        if(call(GU_OUTPUT,0,0,0)) return FAIL(5);
        at+=k;
    }
    return n;
}
static uint64_t vectors(uint64_t fd,uint64_t p,uint64_t n) {
    if(fd!=1 && fd!=2) return FAIL(9);
    if(n>16) return FAIL(22);
    if(n && !access(p,16*n,0)) return FAIL(14);
    uint64_t total=0;
    for(uint64_t i=0;i<n;i++,p+=16) {
        uint64_t addr=get64(p),size=get64(p+8);
        uint64_t r=console(fd,addr,size);
        if(r!=size) return total?total:r;
        total+=r;
    }
    return total;
}
#if EIDOLON_RT_DEBUG
static void note(uint64_t n) {
    for(unsigned i=0;i<DEBUG_SLOTS;i++) if(!S->count[i] || S->id[i]==n) {
        S->id[i]=n; ++S->count[i]; return;
    }
    ++S->other;
}
static void hex(unsigned *at,uint64_t value,unsigned width) {
    static const char digits[]="0123456789abcdef";
    while(width) IO->q.bytes[(*at)++]=digits[(value>>(4*--width))&15];
}
static void label(unsigned *at,const char *p) {
    while(*p) IO->q.bytes[(*at)++]=(uint8_t)*p++;
}
static void report(void) {
    for(unsigned i=0;i<=DEBUG_SLOTS;i++) {
        unsigned n=i==DEBUG_SLOTS?S->other:S->count[i];
        if(!n) continue;
        unsigned at=0;
        if(i<DEBUG_SLOTS) {
            label(&at,"EIDOLON_RT_ENOSYS number=0x"); hex(&at,S->id[i],16);
            label(&at," count=0x");
        } else label(&at,"EIDOLON_RT_ENOSYS other=0x");
        hex(&at,n,8); IO->q.bytes[at++]='\n'; IO->q.n=at; call(GU_OUTPUT,0,0,0);
    }
}
#else
static void note(uint64_t n) { (void)n; }
static void report(void) {}
#endif
static __attribute__((noreturn)) void bootstrap(void) {
    const volatile gu_image_start *image=&S->e.image;
    const uint64_t top=image->stack_top, name=top-8, random=top-32;
    const uint64_t start[]={1,name,0,0,3,image->phdr,4,image->phentsize,5,image->phnum,
        6,PAGE,9,image->entry,11,1,12,1,13,1,14,1,23,0,25,random,31,name,0,0};
    uint64_t sp=(top-64-sizeof(start))&~UINT64_C(15);
    if(!access(sp,top-sp,GU_PERM_WRITE)) stop(GU_EVENT_EXIT,1);
    unsigned low,high;
    __asm__ volatile("rdtsc":"=a"(low),"=d"(high));
    uint64_t seed=((uint64_t)high<<32|low)^image->entry; /* startup cookie, not a crypto RNG */
    put64(random,seed); put64(random+8,~seed^image->phdr);
    put64(name,0x646965); /* argv[0] = "eid" */
    for(unsigned i=0;i<sizeof(start)/sizeof(*start);i++) put64(sp+8*i,start[i]);
    stop(GU_EVENT_LAUNCH,sp);
}
__attribute__((section(".text.gu_entry"),noreturn))
void gu_entry(void) {
    uint16_t cs;
    __asm__ volatile("mov %%cs,%0":"=r"(cs));
    if((cs&3)!=3) __builtin_trap();
    if(S->e.kind==GU_EVENT_STARTUP) bootstrap();
    if(S->e.kind!=GU_EVENT_EXCEPTION) stop(GU_EVENT_REFUSE,0);
    const volatile struct frame *f=&S->e.trapped;
    if(!access(f->rip,2,GU_PERM_EXEC)) stop(GU_EVENT_REFUSE,0);
    const volatile uint8_t *opcode=(const volatile uint8_t *)(uintptr_t)f->rip;
    if(opcode[0]!=0x0f || opcode[1]!=0x05) stop(GU_EVENT_REFUSE,0);
    uint64_t result=FAIL(38),a=f->rdi,b=f->rsi,c=f->rdx;
    switch(f->rax) {
    case 1: result=console(a,b,c); if(result==FAIL(27)) stop(GU_EVENT_EXIT,1); break;
    case 5: result=stat_stdio(a,b); break;
    case 9: result=mmap_anon(f); break;
    case 10:
        result=c==1 && b && b<=GU_RT_IMAGE_MAX && call(GU_VM_READONLY,a,roundpage(b),0)?0:FAIL(22);
        break;
    case 11:
        result=a>=GU_ANON_HIGH && a<GU_ANON_HIGH_END && b && b<=GU_ANON_HIGH_END-a &&
            call(GU_VM_UNMAP,a,roundpage(b),0)?0:FAIL(22);
        break;
    case 12: result=heap_brk(a); break;
    case 16: result=FAIL(25); break;
    case 20: result=vectors(a,b,c); if(result==FAIL(27)) stop(GU_EVENT_EXIT,1); break;
    case 60: case 231: report(); stop(GU_EVENT_EXIT,a);
    case 158: result=a==0x1002 && call(GU_VM_TLS,b,0,0)?0:FAIL(22); break;
    case 202:
        if(b==129 || b==1) result=(a&3) || !access(a,4,GU_PERM_WRITE) || c>0x7fffffff?FAIL(22):0;
        break;
    case 218: result=1; break;
    case 262:
        result=f->r10==0x1000 && access(b,1,0) && !*(const volatile uint8_t *)(uintptr_t)b?
            stat_stdio(a,c):FAIL(9);
        break;
    case 302:
        if(!a && b==3 && !c) {
            result=FAIL(14);
            if(access(f->r10,16,GU_PERM_WRITE)) {
                put64(f->r10,GU_RUNTIME_STACK); put64(f->r10+8,GU_RUNTIME_STACK); result=0;
            }
        }
        break;
    default: break;
    }
    if(result==FAIL(38)) note(f->rax);
    S->e.value=result;
    S->e.next=f->rip+2;
    S->e.clobber0=S->e.next;
    /* A fault carries the exception-resume flag; SYSCALL clears RF before
       copying flags into R11. This is personality policy, not seed policy. */
    S->e.clobber1=f->flags&~(UINT64_C(1)<<16);
    stop(GU_EVENT_DONE,0);
}
