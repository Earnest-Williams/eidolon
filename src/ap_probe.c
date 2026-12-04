#include "ap_probe.h"
#include "clock.h"
#include "serial.h"

enum { PAGE=4096, LINES=512, STACK_BYTES=8192 };
#define BELOW4G (UINT64_C(1)<<32)
enum { AP_SHOOTDOWN_VECTOR=0xf1, AP_WORK_VECTOR=0xf2, AP_PREEMPT_VECTOR=0xf3, AP_TOUCH=1, AP_STOP, AP_FLUSH, AP_CHECK, AP_BIND };
enum { AP_OLD_WORD=0x5a10, AP_NEW_WORD=0x3c20, AP_REUSED_WORD=0x7720 };
typedef struct __attribute__((packed)) { uint16_t limit; uint64_t base; } descriptor;
typedef struct __attribute__((packed)) {
    uint32_t reserved;
    uint64_t rsp[3],reserved2,ist[7],reserved3;
    uint16_t reserved4,iomap;
} ap_tss;
typedef struct __attribute__((packed)) {
    uint16_t lo,cs;
    uint8_t ist,flags;
    uint16_t mid;
    uint32_t hi,zero;
} ap_gate;
_Static_assert(sizeof(ap_tss)==104 && sizeof(ap_gate)==16 && sizeof(descriptor)==10,"x64 descriptor ABI");
typedef struct ap_report_tag {
    uint32_t expected,id,done,task_selector;
    uint64_t challenge,response,stack_seen;
    uint32_t command,ack,seen;
#ifdef EIDOLON_AP_EXEC
    struct ap_report_tag *self;
    ap_resident_work work;
    void *argument;
    unsigned job, core;
#endif
    _Alignas(16) uint64_t gdt[7];
    ap_tss tss;
} ap_report;
_Static_assert(offsetof(ap_report,command)==40 && offsetof(ap_report,ack)==44 &&
               offsetof(ap_report,seen)==48,"AP shootdown assembly fields");
static _Alignas(PAGE) uint64_t tables[8][LINES];
static _Alignas(PAGE) uint64_t payload[2][LINES];
static _Alignas(PAGE) uint8_t stacks[EIDOLON_APIC_LIMIT][STACK_BYTES];
static ap_report reports[EIDOLON_APIC_LIMIT];
static _Alignas(16) ap_gate ap_idt[256];
#ifdef EIDOLON_AP_EXEC
_Static_assert(offsetof(ap_report,self)==56,"AP dispatcher assembly pointer");
enum { AP_JOB_IDLE, AP_JOB_SUBMITTED, AP_JOB_DONE };
static _Alignas(PAGE) uint8_t ap_traps[EIDOLON_APIC_LIMIT][STACK_BYTES], ap_faults[EIDOLON_APIC_LIMIT][PAGE];
static ap_report *ap_ready[EIDOLON_APIC_LIMIT];
static unsigned nready, pool_mask, work_bsp;
static clk_state work_clock;
static int send_ipi(volatile uint32_t *,const clk_state *,unsigned,unsigned);
void ap_dispatch_enter(void);
_Noreturn void ap_dispatch_loop(ap_report *r) {
    for(;;) {
        __asm__ volatile("cli":::"memory");
        if(__atomic_load_n(&r->job,__ATOMIC_ACQUIRE)==AP_JOB_SUBMITTED) {
            r->work(r->argument);
            __atomic_store_n(&r->job,AP_JOB_DONE,__ATOMIC_RELEASE);
            volatile uint32_t *lapic=(volatile uint32_t *)(uintptr_t)0xfee00000u;
            (void)send_ipi(lapic,&work_clock,work_bsp,AP_WORK_VECTOR);
        } else {
            __asm__ volatile("sti; hlt; cli":::"memory");
        }
    }
}
unsigned ap_resident_count(void) { return nready; }
unsigned ap_pool_mask(void) { return pool_mask; }
int ap_resident_done(unsigned slot) {
    return slot<nready && __atomic_load_n(&ap_ready[slot]->job,__ATOMIC_ACQUIRE)==AP_JOB_DONE;
}
int ap_resident_take(unsigned slot) {
    if(slot>=nready) return 0;
    ap_report *r=ap_ready[slot];
    if(__atomic_load_n(&r->job,__ATOMIC_ACQUIRE)!=AP_JOB_DONE) return 0;
    __atomic_store_n(&r->job,AP_JOB_IDLE,__ATOMIC_RELEASE);
    return 1;
}
#endif
void ap_set_descriptors(const descriptor *,const descriptor *);
void ap_stop_trap(void);
void ap_spurious_trap(void);
void ap_shootdown_trap(void);
_Noreturn void ap_touch_mapped_page(void);
extern const uint8_t ap_blob_start[],ap_blob_end[],ap_pm[],ap_lm[],ap_gdt[],ap_pm_jump[],ap_lm_jump[],
                     ap_gdtr_base[],ap_cr3[],ap_entry[],ap_arg[],ap_sp[];

static unsigned apic_id(void) {
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    return b>>24;
}
#ifdef EIDOLON_AP_EXEC
static unsigned physical_core(void) {
    unsigned a,b,c,d,limit;
    __asm__ volatile("cpuid":"=a"(limit),"=b"(b),"=c"(c),"=d"(d):"a"(0),"c"(0));
    const unsigned leaf=limit>=0x1f?0x1f:0x0b;
    if(limit>=leaf) {
        __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(leaf),"c"(0));
        if((b&0xffffu) && ((c>>8)&255u)==1 && d==apic_id()) return d>>(a&31u);
        if(leaf==0x1f) {
            __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x0b),"c"(0));
            if((b&0xffffu) && ((c>>8)&255u)==1 && d==apic_id()) return d>>(a&31u);
        }
    }
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    return !(d&(1u<<28)) || ((b>>16)&255u)==1 ? b>>24 : UINT32_MAX;
}
#endif
static uint64_t apic_mode(void) {
    uint32_t lo,hi;
    __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0x1b));
    return (uint64_t)hi<<32|lo;
}
static uint64_t ap_task(uint64_t seed,unsigned id) {
    for(unsigned i=0;i<257;i++) seed=(seed^(seed>>23)^(id+i))*UINT64_C(0x9e3779b97f4a7c15);
    return seed;
}
static _Noreturn void secondary(ap_report *r) {
    uint64_t current_rsp;
    __asm__ volatile("mov %%rsp,%0":"=r"(current_rsp));
    const descriptor gd={sizeof(r->gdt)-1,(uintptr_t)&r->gdt};
    const descriptor id={sizeof(ap_idt)-1,(uintptr_t)ap_idt};
    ap_set_descriptors(&gd,&id);
    uint16_t tr=0;
    __asm__ volatile("str %0":"=r"(tr));
    r->task_selector=tr;
    r->id=apic_id();
#ifdef EIDOLON_AP_EXEC
    r->core=physical_core();
#endif
    r->stack_seen=current_rsp;
    r->response=ap_task(r->challenge,r->id);
    const uint64_t gs=(uintptr_t)r;
    __asm__ volatile("wrmsr"::"c"(0xc0000101u),"a"((uint32_t)gs),"d"((uint32_t)(gs>>32)):"memory");
    volatile uint32_t *lapic=(volatile uint32_t *)(uintptr_t)0xfee00000u;
    lapic[0x320/4]=lapic[0x330/4]=lapic[0x340/4]=lapic[0x350/4]=lapic[0x360/4]=lapic[0x370/4]=0x10000u;
    lapic[0x80/4]=0;
    lapic[0xf0/4]=0x1ff;
    __atomic_store_n(&r->done,1u,__ATOMIC_RELEASE);
    ap_touch_mapped_page();
}
static void patch(uint8_t *blob,const uint8_t *label,uint64_t value,unsigned n) {
    uint8_t *p=blob+((uintptr_t)label-(uintptr_t)ap_blob_start);
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(value>>(i*8));
}
static uint64_t relocated(const uint8_t *blob,const uint8_t *label) {
    return (uintptr_t)blob+(uintptr_t)label-(uintptr_t)ap_blob_start;
}
static int wait_icr(volatile uint32_t *lapic,const clk_state *clock) {
    const uint64_t start=clk_monotonic_ns(clock);
    while(lapic[0x300/4]&(1u<<12)) {
        if(clk_monotonic_ns(clock)-start>=UINT64_C(10000000)) return 0;
        __asm__ volatile("pause");
    }
    return 1;
}
static int send_ipi(volatile uint32_t *lapic,const clk_state *clock,unsigned id,unsigned low) {
    if(!wait_icr(lapic,clock)) return 0;
    lapic[0x310/4]=id<<24;
    lapic[0x300/4]=low;
    return wait_icr(lapic,clock);
}
#ifdef EIDOLON_AP_EXEC
int ap_resident_submit(unsigned slot,ap_resident_work work,void *arg) {
    if(slot>=nready || !work) return 0;
    ap_report *r=ap_ready[slot];
    if(__atomic_load_n(&r->job,__ATOMIC_ACQUIRE)!=AP_JOB_IDLE) return 0;
    r->work=work;
    r->argument=arg;
    __atomic_store_n(&r->job,AP_JOB_SUBMITTED,__ATOMIC_RELEASE);
    volatile uint32_t *lapic=(volatile uint32_t *)(uintptr_t)0xfee00000u;
    if(!send_ipi(lapic,&work_clock,r->id,AP_WORK_VECTOR)) eidolon_park();
    return 1;
}
int ap_resident_interrupt(unsigned slot) {
    if(slot>=nready) return 0;
    ap_report *r=ap_ready[slot];
    volatile uint32_t *lapic=(volatile uint32_t *)(uintptr_t)0xfee00000u;
    return send_ipi(lapic,&work_clock,r->id,AP_PREEMPT_VECTOR);
}
#endif
static void delay(const clk_state *clock,uint64_t n) {
    const uint64_t start=clk_monotonic_ns(clock);
    while(clk_monotonic_ns(clock)-start<n) __asm__ volatile("pause");
}
static int result_ready(const ap_report *r,const clk_state *clock,uint64_t n) {
    const uint64_t start=clk_monotonic_ns(clock);
    while(!__atomic_load_n(&r->done,__ATOMIC_ACQUIRE)) {
        if(clk_monotonic_ns(clock)-start>=n) return 0;
        __asm__ volatile("pause");
    }
    return 1;
}
static int wait_ack(const ap_report *r,const clk_state *clock,unsigned phase) {
    const uint64_t start=clk_monotonic_ns(clock);
    while(__atomic_load_n(&r->ack,__ATOMIC_ACQUIRE)!=phase) {
        if(clk_monotonic_ns(clock)-start>=UINT64_C(100000000)) return 0;
        __asm__ volatile("pause");
    }
    return 1;
}
static int shootdown_phase(const eidolon_processor_boot *info,volatile uint32_t *lapic,
                           const clk_state *clock,unsigned bsp,unsigned phase) {
    for(unsigned i=0;i<info->count;i++) if(info->id[i]!=bsp) {
        ap_report *r=&reports[i];
        __atomic_store_n(&r->command,phase,__ATOMIC_RELEASE);
        if(!send_ipi(lapic,clock,info->id[i],AP_SHOOTDOWN_VECTOR)) return 0;
    }
    for(unsigned i=0;i<info->count;i++)
        if(info->id[i]!=bsp && !wait_ack(&reports[i],clock,phase)) return 0;
    return 1;
}
static int shootdown_check(const eidolon_processor_boot *info,volatile uint32_t *lapic,
                           const clk_state *clock,unsigned bsp) {
    for(unsigned i=0;i<info->count;i++) if(info->id[i]!=bsp &&
       (!wait_ack(&reports[i],clock,AP_TOUCH) || reports[i].seen!=AP_OLD_WORD)) return 0;
    if(!shootdown_phase(info,lapic,clock,bsp,AP_STOP)) return 0;
    __atomic_store_n(&tables[7][0],0,__ATOMIC_RELEASE);
    if(!shootdown_phase(info,lapic,clock,bsp,AP_FLUSH)) return 0;
    payload[0][0]=AP_REUSED_WORD;
    __atomic_store_n(&tables[7][0],(uintptr_t)payload[1]|UINT64_C(0x8000000000000003),__ATOMIC_RELEASE);
    if(!shootdown_phase(info,lapic,clock,bsp,AP_CHECK)) return 0;
    for(unsigned i=0;i<info->count;i++)
        if(info->id[i]!=bsp && reports[i].seen!=AP_NEW_WORD) return 0;
    return 1;
}
void ap_probe_run(const eidolon_handoff *h) {
    const eidolon_processor_boot *info=&h->processors;
    const unsigned bsp=apic_id();
    unsigned online=1,boot_found=0;
    if(info->count>EIDOLON_APIC_LIMIT) return;
    for(unsigned i=0;i<info->count;i++) if(info->id[i]==bsp) ++boot_found;
    if(boot_found!=1) { serial_write("EIDOLON_AP_REFUSED topology\n"); return; }
    if(info->count==1) goto report;
    const unsigned size=(unsigned)((uintptr_t)ap_blob_end-(uintptr_t)ap_blob_start);
    if(!size || size>PAGE || info->trampoline<PAGE || info->trampoline>0x9f000 ||
       (info->trampoline&(PAGE-1)) || (uintptr_t)(stacks+EIDOLON_APIC_LIMIT)>BELOW4G ||
       (uintptr_t)(reports+EIDOLON_APIC_LIMIT)>BELOW4G || (uintptr_t)secondary>=BELOW4G ||
       (uintptr_t)(ap_idt+256)>BELOW4G || (uintptr_t)ap_stop_trap>=BELOW4G ||
       (uintptr_t)(tables+8)>BELOW4G || (uintptr_t)(payload+2)>BELOW4G || (apic_mode()&UINT64_C(0x000ffffffffffc00))!=UINT64_C(0xfee00800)) {
        serial_write("EIDOLON_AP_REFUSED backing-or-apic\n"); return;
    }
    clk_state clock;
    clk_init(&clock,h->rtc_century);
    if(!clock.calibrated) { serial_write("EIDOLON_AP_REFUSED uncalibrated\n"); return; }
    tables[0][0]=(uintptr_t)tables[1]|3u;
    for(unsigned g=0;g<4;g++) {
        tables[1][g]=(uintptr_t)tables[g+2]|3u;
        for(unsigned j=0;j<LINES;j++)
            tables[g+2][j]=((uint64_t)g<<30)|((uint64_t)j<<21)|UINT64_C(0x83);
    }
    tables[1][4]=(uintptr_t)tables[6]|3u;
    tables[6][0]=(uintptr_t)tables[7]|3u;
    tables[7][0]=(uintptr_t)payload[0]|UINT64_C(0x8000000000000003);
    payload[0][0]=AP_OLD_WORD;
    payload[1][0]=AP_NEW_WORD;
    uint8_t *const blob=(uint8_t *)(uintptr_t)info->trampoline;
    for(unsigned i=0;i<size;i++) ((volatile uint8_t *)blob)[i]=ap_blob_start[i];
    patch(blob,ap_pm_jump,relocated(blob,ap_pm),4);
    patch(blob,ap_lm_jump,relocated(blob,ap_lm),4);
    patch(blob,ap_gdtr_base,relocated(blob,ap_gdt),4);
    patch(blob,ap_cr3,(uintptr_t)tables,4);
    patch(blob,ap_entry,(uintptr_t)secondary,8);
    volatile uint32_t *const lapic=(volatile uint32_t *)(uintptr_t)info->lapic_base;
    const uintptr_t halt=(uintptr_t)ap_stop_trap;
    for(unsigned i=0;i<256;i++)
        ap_idt[i]=(ap_gate){(uint16_t)halt,8,0,0x8e,(uint16_t)(halt>>16),(uint32_t)(halt>>32),0};
    const uintptr_t shoot=(uintptr_t)ap_shootdown_trap, spurious=(uintptr_t)ap_spurious_trap;
    ap_idt[AP_SHOOTDOWN_VECTOR]=(ap_gate){(uint16_t)shoot,8,0,0x8e,(uint16_t)(shoot>>16),(uint32_t)(shoot>>32),0};
    ap_idt[255]=(ap_gate){(uint16_t)spurious,8,0,0x8e,(uint16_t)(spurious>>16),(uint32_t)(spurious>>32),0};
#ifdef EIDOLON_AP_EXEC
    const uintptr_t wake=(uintptr_t)ap_work_wake;
    ap_idt[AP_WORK_VECTOR]=(ap_gate){(uint16_t)wake,8,0,0x8e,(uint16_t)(wake>>16),(uint32_t)(wake>>32),0};
    ap_idt[AP_PREEMPT_VECTOR]=ap_idt[AP_WORK_VECTOR];
#endif
    const unsigned sipi=0x600u|((unsigned)info->trampoline>>12);
    for(unsigned i=0;i<info->count;i++) {
        const unsigned id=info->id[i];
        if(id==bsp) continue;
        ap_report *r=&reports[i];
        r->expected=id;
        r->challenge=UINT64_C(0xa1855097f43bc800)+i;
        const uintptr_t base=(uintptr_t)stacks[i], top=base+STACK_BYTES;
        r->gdt[1]=UINT64_C(0x00af9a000000ffff);
        r->gdt[2]=UINT64_C(0x00cf92000000ffff);
        const uint64_t tss=(uintptr_t)&r->tss;
        r->gdt[5]=(sizeof(r->tss)-1)|((tss&0xffffff)<<16)|UINT64_C(0x0000890000000000)|
                  ((tss&0xff000000)<<32);
        r->gdt[6]=tss>>32;
        r->tss.rsp[0]=top;
#ifdef EIDOLON_AP_EXEC
        r->self=r;
        r->gdt[3]=UINT64_C(0x00cff2000000ffff);
        r->gdt[4]=UINT64_C(0x00affa000000ffff);
        r->tss.rsp[0]=(uintptr_t)ap_traps[i]+STACK_BYTES;
        r->tss.ist[0]=(uintptr_t)ap_faults[i]+PAGE;
#endif
        r->tss.iomap=sizeof(r->tss);
        patch(blob,ap_sp,top,8);
        patch(blob,ap_arg,(uintptr_t)r,8);
        __asm__ volatile("mfence":::"memory");
        if(!send_ipi(lapic,&clock,id,0xc500u)) break;
        delay(&clock,UINT64_C(10000000));
        if(!send_ipi(lapic,&clock,id,0x8500u)) break;
        delay(&clock,UINT64_C(200000));
        if(!send_ipi(lapic,&clock,id,sipi)) break;
        if(!result_ready(r,&clock,UINT64_C(1000000)) &&
           (!send_ipi(lapic,&clock,id,sipi) || !result_ready(r,&clock,UINT64_C(100000000)))) break;
        if(r->id!=r->expected || r->task_selector!=40 || r->stack_seen<base || r->stack_seen>=top ||
           r->response!=ap_task(r->challenge,id)) break;
        ++online;
        serial_write("EIDOLON_AP_WORK apic="); serial_hex_width(id,2); serial_write("\n");
    }
    if(online==info->count && shootdown_check(info,lapic,&clock,bsp)) {
        serial_write("EIDOLON_AP_SHOOTDOWN stopped flushed remapped\n");
#ifdef EIDOLON_AP_EXEC
        if(shootdown_phase(info,lapic,&clock,bsp,AP_BIND)) {
            work_clock=clock;
            work_bsp=bsp;
            unsigned known=physical_core()!=UINT32_MAX;
            const unsigned bsp_core=physical_core();
            for(unsigned i=0;i<info->count;i++) if(info->id[i]!=bsp) {
                ap_report *r=&reports[i];
                unsigned first=r->core!=bsp_core;
                if(r->core==UINT32_MAX) known=0;
                for(unsigned j=0;j<nready;j++) if(ap_ready[j]->core==r->core) first=0;
                if(first) pool_mask|=1u<<(nready+1);
                ap_ready[nready++]=r;
            }
            if(!known) pool_mask=0;
        } else serial_write("EIDOLON_AP_DISPATCH refused\n");
#endif
    } else serial_write("EIDOLON_AP_SHOOTDOWN refused\n");
report:
    serial_write("EIDOLON_AP_PROBE expected="); serial_hex_width(info->count,2);
    serial_write(" online="); serial_hex_width(online,2); serial_write("\n");
}
