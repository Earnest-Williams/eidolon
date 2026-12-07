#ifdef EIDOLON_AP_EXEC
#include "../src/ap_probe.h"
#include "../src/core_pool.h"
#endif
#include "guest_abi.h"
#include "console_invisible.h"
#ifdef EIDOLON_MODEL_LINK
#include "model_link.h"
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
#include "native_fs_receipt.h"
#include "../src/hash.h"
#endif
#include "runtime.h"
#ifdef EIDOLON_BUILD_HANDOFF
#include "build_handoff.h"
#include "../src/hash.h"
#endif
#ifdef EIDOLON_GUEST_NATIVE
#include "byte_ops.h"
#include "../src/clock.h"
#include "../src/entropy.h"
#ifdef EIDOLON_GUEST_NATIVE
#include "../src/console.h"
#include "../src/display.h"
#include "../src/keyboard.h"
#include "../src/usb_keyboard.h"
#include "../src/log.h"
#include "../src/ioapic.h"
#include "../src/crash_policy.h"
#include "../src/hpet.h"
#include "../src/nvme.h"
#include "../src/settings.h"
#endif
#endif
#ifdef EIDOLON_PKG_CODECS
#include "object_codec.h"
#ifdef EIDOLON_PKG_RECODE
#include "../shell/eid_object.h"
#endif
#endif
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
#include "broker.h"
#endif
#if defined(EIDOLON_BROKER_CLIENT_LEASES) || defined(EIDOLON_FRAME_SEED)
#include "frame_seed.h"
#endif
#ifdef EIDOLON_FRAME_FIXTURE
#include "frame_pool.h"
#endif
#ifdef EIDOLON_GUEST_LUAU
#include "../shell/eid_package.h"
#endif
#include "../shell/eid_dispatch.h"
#include "../src/handoff.h"
#include "../src/serial.h"
#include "../src/x86_io.h"

#define PAGE 4096
#define NX (UINT64_C(1)<<63)
#define P 1
#define RW 2
#define US 4
#define LARGE 128
#define IDENTITY_LIMIT (UINT64_C(1)<<32)
_Static_assert(sizeof(struct frame)==22*8 && offsetof(struct frame,cs)==18*8,"trap ABI");
_Static_assert(sizeof(gu_mail)<=2*PAGE,"mailbox bounds");
_Static_assert((GU_STACK&UINT64_C(0x1fffff))+GU_RUNTIME_STACK<=UINT64_C(0x200000),"user stack fits its page table");
struct __attribute__((packed)) table { uint16_t limit; uint64_t base; };
struct __attribute__((packed)) gate { uint16_t lo,cs; uint8_t ist,attr; uint16_t mid; uint32_t hi,zero; };
struct __attribute__((packed)) tss {
    uint32_t pad1; uint64_t rsp[3],pad2,ist[7],pad3; uint16_t pad4,iomap;
};
_Static_assert(sizeof(struct tss)==104 && offsetof(struct tss,rsp)==4,"TSS ABI");
static _Alignas(16) struct tss task;
static _Alignas(16) struct gate idt[256];
static _Alignas(16) uint64_t gdt[7];
static _Alignas(PAGE) uint64_t pml4[512],pdpt[512],low[4][512],up[512];
static _Alignas(PAGE) uint8_t trap_stack[4*PAGE];
#ifndef EIDOLON_RT_DEMAND
static _Alignas(PAGE) uint64_t pages[512];
static _Alignas(PAGE) uint8_t mail[2*PAGE];
#endif
#if defined(EIDOLON_RT_DEMAND)
/* Native user stacks are owned by the active worker. */
#elif defined(EIDOLON_GUEST_LUAU)
static _Alignas(PAGE) uint8_t user_stack[GU_RUNTIME_STACK];
#else
static _Alignas(PAGE) uint8_t code[4*PAGE],user_stack[4*PAGE];
#endif
#ifndef EIDOLON_BROKER
static efs fs;
static efs_service svc;
#ifdef EIDOLON_NATIVE_BROKER_FS
_Static_assert((int)EI_PATH==(int)EFS_PATH,"directory operand bounds");
enum { DIR_DRAFT_OPS=8, NATIVE_FS_COMMIT=0x100 };
#define WORKSPACE_FILE "/system/native-workspace"
typedef struct {
    unsigned op,n;
    char name[EI_PATH];
    uint8_t data[EI_DATA];
} dir_edit;
#endif
#if defined(EIDOLON_GUEST_NATIVE) && defined(EIDOLON_LAUNCH) && defined(EIDOLON_RT_DEMAND)
#define EIDOLON_LAUNCH_RESIDENT 1
typedef struct {
    unsigned active;
#ifdef EIDOLON_MODEL_LINK
    unsigned model_requests, model_wait_seconds;
#endif
#ifdef EIDOLON_BUILD_HANDOFF
    unsigned handoff_mode;
#endif
    void *root;
#ifdef EIDOLON_AP_EXEC
    void *parent;
#endif
    gu_elf_read read;
    void *ctx;
    size_t size;
    const char *const *args;
    unsigned argc;
    uint64_t time_ms, memory_bytes, granted, deadline_ns;
    uint64_t frame_parent, exec_lease, cpu_left_ns;
    unsigned managed;
#ifdef EIDOLON_AP_EXEC
    unsigned ap_slot, child_ap, ap_reported, bsp_overlap, detached;
    unsigned pool, weight, cores_used, borrowed_slices, borrowed_mask, reserved_ticks, parallel, running_cpus, carved;
    unsigned stranded, retain_frames, virtual_capture, queued_key;
    gu_key virtual_key;
    unsigned reserved_fast, local_calls, out_line_n;
    uint8_t out_line[512];
    uint64_t virtual_time, tree_virtual_time, ap_ticks;
    uint64_t quota_epoch, quota_start;
    unsigned quota_share, quota_used;
#endif
    gu_cap caps[GU_LAUNCH_CAPS_MAX];
    unsigned ncaps;
    /* origin is 0 for a file granted at launch or by a parent, else the
       handle of the directory it was opened through. */
    struct { uint64_t handle, lease, origin; } files[GU_LAUNCH_FILES_MAX+GU_LAUNCH_OPEN_MAX];
    unsigned nfiles;
    /* A read-only directory grant: the directory's stable identity and
       binding, rechecked on every use; handle 0 means none. */
    struct { uint64_t handle; efs_target target; char anchor[EFS_PATH]; } dir;
    /* A write grant: one file, by identity; edits go to the sandbox's draft. */
    struct { uint64_t handle; efs_target target; } write;
    uint64_t next_handle;
    unsigned status;
    const char *reason;
    uint64_t maps_denied; /* maps the memory budget refused; not fatal */
} launch_state;
#endif
typedef struct {
    ei_reply reply;
    uint64_t owner;
    es_transaction tx;
    int sealed, output_mid_line;
    unsigned call_count, output_budget, cpu_ticks, thread_cursor;
#ifdef EIDOLON_GUEST_NATIVE
    uint64_t map_budget;
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
    launch_state launch;
#endif
#ifdef EIDOLON_GUEST_NATIVE
    uint64_t input_deadline_ns;
    unsigned key_captured;
#endif
#ifdef EIDOLON_RT_DEMAND
    gu_address_space address_space;
    gu_mail mail_snapshot;
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    struct {
        efs_target target;
        uint64_t session;
        unsigned restricted, writable, directory;
        char anchor[EFS_PATH];
    } file_grant;
    struct {
        efs_target target;
        uint64_t offset;
        unsigned op, n, sealed;
        uint8_t data[EI_DATA], digest[32];
    } file_draft;
    struct {
        efs_target target;
        char anchor[EFS_PATH];
        unsigned count,sealed,saved;
        dir_edit edit[DIR_DRAFT_OPS];
        uint8_t digest[32];
    } dir_draft;
    uint64_t workspace_snapshot;
    uint8_t draft_digest[32];
#endif
#ifdef EIDOLON_GUEST_LUAU
    struct {
        uint8_t data[PK_SOURCE];
        char leaf[PK_FILE+1];
        unsigned view;
        size_t size, next;
    } package_source;
    pkg_ref package_views[PK_VIEWS];
    unsigned nview, invalid_views, health_init, health_reads;
#endif
} gu_sandbox;
static gu_sandbox worker_sandbox;
#ifdef EIDOLON_GUEST_NATIVE
static gu_sandbox *key_capture_owner;
static int sandbox_capture(gu_sandbox *sandbox,int on) {
    if(on) {
        if(key_capture_owner && key_capture_owner!=sandbox) return 0;
        key_capture_owner=sandbox;
    } else if(key_capture_owner==sandbox) {
        key_capture_owner=0;
    } else {
        return 1;
    }
    sandbox->key_captured=(unsigned)(on!=0);
    console_capture(on);
    return 1;
}
#endif
#ifdef EIDOLON_RT_DEMAND
#define SPACE_ARGS(sandbox) &(sandbox)->address_space,
#else
#define SPACE_ARGS(sandbox)
#endif
static uint64_t storage_session_serial;
#ifdef EIDOLON_GUEST_LUAU
static uint64_t package_verified,package_continued;
#endif
#endif
#ifdef EIDOLON_GUEST_NATIVE
/* Boot-lifetime kernel time and entropy, set up before storage mounts. */
static clk_state boot_clock;
static ent_state boot_entropy;
/* UTC nanoseconds for EidolonFS timestamps, 0 when wall time is
   unavailable or before 1970 (recorded on disk as unknown). */
static uint64_t gk_wall_ns(void *ctx) {
    int64_t s;
    uint32_t ns;
    if(!clk_wall((const clk_state *)ctx,&s,&ns) || s<0 ||
       (uint64_t)s>(UINT64_MAX-ns)/UINT64_C(1000000000)) return 0;
    return (uint64_t)s*UINT64_C(1000000000)+ns;
}
void gk_bind_storage(efs *f) {
    /* An unhealthy or absent source is never bound: random-ID creation
       then reports EFS_UNSUPPORTED instead of drawing from it. */
    efs_set_entropy(f,boot_entropy.status==ENT_OK?ent_efs:0,&boot_entropy);
    efs_set_clock(f,gk_wall_ns,&boot_clock);
}
/* The kernel log: every status line wrapped in KLOG_BEGIN/KLOG_END is
   captured from the serial byte stream into the ring, so the serial text
   and the log text are the same. The local console sees every byte. */
static log_state klog;
static uint64_t klog_boot, klog_flushed;
static uint64_t gk_mono(void *ctx) {
    const clk_state *c=ctx;
    return c->calibrated?clk_monotonic_ns(c):0;
}
static uint64_t gk_tsc(void) {
    uint32_t lo,hi;
    __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
    return ((uint64_t)hi<<32)|lo;
}
/* Status lines are log entries first. While an entry is open its bytes go
   to the log, and the sink below renders each committed entry: always
   during a controller command (it is the command's reply), otherwise only
   at or above the log.console level. */
static unsigned klog_console_level=LOG_INFO, klog_command;
static int gk_capture(uint8_t b) {
    if(!klog.depth) return 0;
    log_byte(&klog,b);
    return 1;
}
static void gk_sink(const log_entry *e,void *ctx) {
    (void)ctx;
    if(!klog_command && e->level<klog_console_level) return;
    serial_emit(e->text,e->len);
    if(e->flags&LOG_TRUNCATED) serial_emit(" [truncated]",12);
    serial_emit("\n",1);
}
static void gk_mirror(uint8_t b) {
    console_feed(b);
    /* Output that is not followed by an input wait (a long-running
       program) still reaches the screen, at most about 20 times a second. */
    if(b=='\n' && boot_clock.calibrated) {
        const uint64_t now=gk_tsc();
        if(now-klog_flushed>boot_clock.hz/20) { console_flush(); klog_flushed=gk_tsc(); }
    }
}
#define KLOG_BEGIN(subsystem,level) log_begin(&klog,subsystem,level)
#define KLOG_END() log_end(&klog)
#else
#define KLOG_BEGIN(subsystem,level) ((void)0)
#define KLOG_END() ((void)0)
#endif
static volatile uint32_t *apic;
/* Interrupts delivered per vector (64 timer, 65 keyboard, 66 serial,
   67 NVMe MSI-X, 68 HPET timer 0):
   counted by the trap entry for wakes from an idle HLT and here for exits
   from ring 3. */
uint64_t gu_irq_counts[5];
/* A kernel fault runs the crash handler on a stack of its own; a double
   fault (say, a kernel stack overflow) arrives on another through IST1. */
static _Alignas(16) uint8_t crash_stack[16384], fault_stack[8192];
uint8_t *gu_crash_stack_top=crash_stack+sizeof(crash_stack);
void gu_df(void);
enum { IRQ_KEYBOARD=65, IRQ_SERIAL=66, IRQ_NVME=67, IRQ_HPET=68 };
#ifdef EIDOLON_GUEST_NATIVE
static unsigned irq_keyboard_routed, irq_serial_routed, irq_idle, irq_ready;
static uint64_t irq_exits[5];
static hpet_state hpet;
static unsigned hpet_ready, hpet_stalled;
static uint64_t gk_tsc(void);
static void timed_sleep(void);
#ifdef EIDOLON_MODEL_LINK
static void timed_sleep_for(unsigned,unsigned);
#endif
/* The main counter moves within about 1 ms (TSC time, or a bounded spin
   before calibration). */
static int hpet_advances(void) {
    const uint64_t h0=hpet_counter(&hpet), t0=gk_tsc();
    const uint64_t budget=boot_clock.calibrated?boot_clock.hz/1000:UINT64_C(50000000);
    while(gk_tsc()-t0<budget) {
        if(hpet_counter(&hpet)!=h0) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}
static int64_t hpet_ppm;
static uint64_t key_call(gu_sandbox *sandbox,uint64_t op,uint64_t arg,uint8_t *reply);
#endif
#ifndef EIDOLON_GUEST_NATIVE
_Noreturn void gu_crash(const struct frame *t) {
    serial_write("\nEIDOLON_KERNEL_FAULT vector="); serial_hex_width(t->vec,2);
    serial_write(" rip="); serial_hex(t->rip); serial_write("\n");
    for(;;) __asm__ volatile("cli; hlt");
}
#endif
/* A device interrupt or a spurious one ended a ring-3 slice: service it
   and let the caller resume the same program. Returns 0 for anything else. */
static int gk_irq_exit(uint64_t vec) {
    if(vec==255) return 1;
#ifdef EIDOLON_GUEST_NATIVE
    if(vec>=IRQ_KEYBOARD && vec<=IRQ_HPET) {
        ++irq_exits[vec-64];
        /* The keyboard byte is read now, so keys reach a capturing program
           while it runs. Serial bytes stay in the UART until read. */
        if(vec==IRQ_KEYBOARD) console_service();
        apic[0xb0/4]=0;
        return 1;
    }
#endif
    return 0;
}
typedef struct {
    uint64_t address, elapsed_ns;
    unsigned programmed, remaining, entered, charged, refused, fast_calls, fast_only;
} worker_slice;

typedef struct {
    struct frame regs;
    _Alignas(16) uint8_t fx[512];
    uint64_t fs_base;
    unsigned slice_ticks;
#ifdef EIDOLON_LAUNCH_RESIDENT
    uint64_t waiting_for, wait_until;
#endif
#ifdef EIDOLON_RT_DEMAND
    gu_mail *mail_snapshot;
    unsigned mail_pending, mail_index;
#ifdef EIDOLON_AP_EXEC
    worker_slice ap_result;
    unsigned ap_ready, input_op;
    uint64_t input_until;
#endif
#endif
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    struct frame saved_exception;
    uint64_t image_entry;
    unsigned handling;
#endif
} gu_thread;
_Static_assert(offsetof(gu_thread,regs)==0 && offsetof(gu_thread,fx)==176 &&
               offsetof(gu_thread,fs_base)==688 && _Alignof(gu_thread)>=16,"thread trap ABI");
typedef struct {
    gu_thread *running;
    uint64_t saved_rsp, old_cr3, kernel_fs;
    _Alignas(16) uint8_t kernel_fx[512];
} gu_cpu_context;
_Static_assert(offsetof(gu_cpu_context,saved_rsp)==8 && offsetof(gu_cpu_context,old_cr3)==16 &&
               offsetof(gu_cpu_context,kernel_fs)==24 && offsetof(gu_cpu_context,kernel_fx)==32,
               "CPU trap ABI");
static gu_cpu_context boot_cpu_context;
#ifdef EIDOLON_AP_EXEC
enum { IRQ_AP_PREEMPT=243 };
void gu_irq_ap_preempt(void);
#endif
unsigned gu_boot_apic_id;
#ifndef EIDOLON_BROKER
static gu_thread worker_thread;
#endif
extern const uint8_t gu_blob_start[],gu_blob_end[];
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
extern const uint8_t gu_personality_blob[],gu_personality_blob_end[];
static _Alignas(PAGE) uint8_t personality_code[4*PAGE],personality_event[PAGE],
    personality_stack[GU_PERSONALITY_STACK_BYTES];
_Static_assert(GU_STACK+GU_RUNTIME_STACK+PAGE<=GU_PERSONALITY_CODE &&
               GU_PERSONALITY_CODE+sizeof(personality_code)<=GU_PERSONALITY_EVENT &&
               GU_PERSONALITY_EVENT+2*PAGE<=GU_PERSONALITY_STACK &&
               GU_PERSONALITY_STACK+GU_PERSONALITY_STACK_BYTES<=GU_CODE+2*1024*1024,
               "personality code, event and stack mapping bounds");
#endif
void gu_install(const struct table *,const struct table *);
void gu_resume(gu_thread *,uint64_t cr3);
void gu_gp(void),gu_pf(void),gu_ud(void),gu_default(void),gu_othererr(void),gu_sys(void),gu_irq(void),gu_spurious(void),
     gu_irq_keyboard(void),gu_irq_serial(void),gu_irq_nvme(void),gu_irq_hpet(void);

static void bytes(void *out,const void *in,size_t n) {
#ifdef EIDOLON_GUEST_NATIVE
    gu_copy_bytes(out,in,n);
#else
    volatile unsigned char *d=out; const unsigned char *s=in;
    for(size_t i=0;i<n;i++) d[i]=s[i];
#endif
}
static void clear(void *out,size_t n) {
#ifdef EIDOLON_GUEST_NATIVE
    gu_zero_bytes(out,n);
#else
    volatile unsigned char *d=out; for(size_t i=0;i<n;i++) d[i]=0;
#endif
}
static uint64_t msr(unsigned n) {
    unsigned a,d;
    __asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(n));
    return (uint64_t)d<<32|a;
}
static void set_msr(unsigned n,uint64_t v) {
    __asm__ volatile("wrmsr"::"a"((unsigned)v),"d"((unsigned)(v>>32)),"c"(n):"memory");
}
static unsigned features(unsigned leaf,unsigned sub,unsigned reg) {
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(leaf),"c"(sub));
    return reg==0?a:reg==1?b:reg==2?c:d;
}
static void gate(unsigned n,void (*fn)(void),unsigned dpl) {
    uint64_t addr=(uintptr_t)fn;
    idt[n]=(struct gate){(uint16_t)addr,8,0,(uint8_t)(0x8e|(dpl<<5)),(uint16_t)(addr>>16),(uint32_t)(addr>>32),0};
}
#ifndef EIDOLON_RT_DEMAND
static void map_user(uint64_t virt,const uint8_t *phys,unsigned n,uint64_t flags) {
    for(unsigned i=0;i<n;i++) pages[((virt>>12)&511)+i]=(uintptr_t)(phys+i*PAGE)|P|US|flags;
}
#endif
#ifdef EIDOLON_GUEST_LUAU
extern const uint8_t __ImageBase[];
static unsigned peek(const uint8_t *p,unsigned n) {
    unsigned v=0; for(unsigned i=0;i<n;i++) v|=(unsigned)p[i]<<(8*i);
    return v;
}
static int safe_image_range(void) {
    const uint8_t *p=__ImageBase;
    const uint64_t base=(uintptr_t)p;
    if(base>=IDENTITY_LIMIT || peek(p,2)!=0x5a4d) return 0;
    unsigned off=peek(p+60,4);
    if(off>PAGE-84 || peek(p+off,4)!=0x4550 || peek(p+off+24,2)!=0x20b) return 0;
    uint64_t size=peek(p+off+24+56,4);
    return size && size<=IDENTITY_LIMIT-base &&
        (base+size<=GU_RT_WINDOW_BASE || base>=GU_RT_WINDOW_END);
}
#endif
static int platform(void) {
#ifdef EIDOLON_GUEST_LUAU
    if(!safe_image_range()) { serial_write("EIDOLON_GUEST_IMAGE_RANGE_REFUSED\n"); return 0; }
#endif
    uintptr_t sp,cr4;
    __asm__ volatile("mov %%rsp,%0; mov %%cr4,%1":"=r"(sp),"=r"(cr4));
    if(sp>=IDENTITY_LIMIT || (uintptr_t)(trap_stack+sizeof(trap_stack))>=IDENTITY_LIMIT ||
#ifndef EIDOLON_RT_DEMAND
       (uintptr_t)(user_stack+sizeof(user_stack))>=IDENTITY_LIMIT ||
#endif
       !(cr4&(1u<<9)) || (cr4&(1u<<12)) ||
       features(0x80000000,0,0)<0x80000001 || !(features(0x80000001,0,3)&(1u<<20)) ||
       !(features(1,0,3)&(1u<<9))) return 0;
#if defined(EIDOLON_RT_DEMAND) || defined(EIDOLON_BROKER_CLIENT_LEASES)
    if(cr4&(UINT64_C(1)<<17)) return 0; /* recycle only without PCID */
#endif
    uint64_t a=msr(0x1b);
    if((a&0xC00)!=0x800 || (a&UINT64_C(0x000ffffffffff000))!=0xfee00000) return 0;
    apic=(volatile uint32_t *)(uintptr_t)0xfee00000;
    /* Drop firmware global entries, unsaved AVX, and user-controlled FS/GS bases. */
    cr4&=~((UINT64_C(1)<<7)|(UINT64_C(1)<<16)|(UINT64_C(1)<<18));
    __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
    /* Keep the fixed interrupt ABI as the only user privilege transition;
       do not inherit firmware fast syscall entry points. */
    set_msr(0xc0000080,(msr(0xc0000080)|(1u<<11))&~UINT64_C(1));
    if(features(1,0,3)&(1u<<11)) set_msr(0x174,0);
#ifndef EIDOLON_GUEST_LUAU
    size_t image=(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start;
    if(!image || image>sizeof(code)) return 0;
    bytes(code,gu_blob_start,image);
#endif
    pml4[0]=(uintptr_t)pdpt|P|RW|US;
    for(unsigned g=0;g<4;g++) {
        pdpt[g]=(uintptr_t)low[g]|P|RW;
        for(unsigned i=0;i<512;i++) low[g][i]=((uint64_t)g<<30)|((uint64_t)i<<21)|P|RW|LARGE;
    }
    pdpt[4]=(uintptr_t)up|P|RW|US;
#ifndef EIDOLON_RT_DEMAND
    up[1]=(uintptr_t)pages|P|RW|US;
#ifndef EIDOLON_GUEST_LUAU
    map_user(GU_CODE,code,(unsigned)((image+PAGE-1)/PAGE),0);
#else
    pdpt[1]|=US; /* each low identity PDE independently stays supervisor-only */
#ifndef EIDOLON_GUEST_NATIVE
    size_t personality_bytes=(uintptr_t)gu_personality_blob_end-(uintptr_t)gu_personality_blob;
    if(!personality_bytes || personality_bytes>sizeof(personality_code)) return 0;
    bytes(personality_code,gu_personality_blob,personality_bytes);
    map_user(GU_PERSONALITY_CODE,personality_code,(unsigned)((personality_bytes+PAGE-1)/PAGE),0);
    map_user(GU_PERSONALITY_EVENT,personality_event,1,RW|NX);
    map_user(GU_PERSONALITY_STACK,personality_stack,GU_PERSONALITY_STACK_BYTES/PAGE,RW|NX);
#endif
#endif
    map_user(GU_MAIL,mail,2,RW|NX);
    map_user(GU_STACK,user_stack,sizeof(user_stack)/PAGE,RW|NX);
#endif
    gdt[1]=UINT64_C(0x00af9a000000ffff); gdt[2]=UINT64_C(0x00cf92000000ffff);
    gdt[3]=UINT64_C(0x00cff2000000ffff); gdt[4]=UINT64_C(0x00affa000000ffff);
    uint64_t base=(uintptr_t)&task;
    gdt[5]=(sizeof(task)-1)|((base&0xffffff)<<16)|UINT64_C(0x0000890000000000)|((base&0xff000000)<<32);
    gdt[6]=base>>32;
    task.rsp[0]=(uintptr_t)trap_stack+sizeof(trap_stack);
    task.ist[0]=(uintptr_t)fault_stack+sizeof(fault_stack);
    task.iomap=sizeof(task);
    for(unsigned i=0;i<256;i++) gate(i,gu_default,0);
    const unsigned errors[]={8,10,11,12,17,21,29,30};
    for(unsigned i=0;i<sizeof(errors)/sizeof(*errors);i++) gate(errors[i],gu_othererr,0);
    gate(6,gu_ud,0); gate(13,gu_gp,0); gate(14,gu_pf,0);
    gate(64,gu_irq,0); gate(128,gu_sys,3); gate(255,gu_spurious,0);
    gate(IRQ_KEYBOARD,gu_irq_keyboard,0); gate(IRQ_SERIAL,gu_irq_serial,0);
    gate(IRQ_NVME,gu_irq_nvme,0); gate(IRQ_HPET,gu_irq_hpet,0);
    gate(8,gu_df,0); idt[8].ist=1;
    struct table gd={sizeof(gdt)-1,(uintptr_t)gdt},id={sizeof(idt)-1,(uintptr_t)idt};
    gu_install(&gd,&id);
    gu_boot_apic_id=features(1,0,1)>>24;
#ifdef EIDOLON_AP_EXEC
    gate(0xf2,ap_work_wake,0);
    gate(IRQ_AP_PREEMPT,gu_irq_ap_preempt,0);
#endif
    set_msr(0xc0000101,(uintptr_t)&boot_cpu_context);
    set_msr(0xc0000102,0);
    x86_out8(0x21,0xff); x86_out8(0xa1,0xff);
    apic[0x80/4]=0; apic[0xf0/4]=0x1ff;
    apic[0x320/4]=0x10040; apic[0x3e0/4]=3;
    return 1;
}
#ifdef EIDOLON_PKG_CODECS
enum { CODEC_RX=4, CODEC_STACK=4, CODEC_INPUT=(OC_ENCODED_MAX+PAGE-1)/PAGE,
       CODEC_OUTPUT=OC_MAX/PAGE };
extern const uint8_t gu_codec_blob[],gu_codec_blob_end[];
#if EIDOLON_PKG_TEST
static unsigned codec_spin;
#endif
#ifndef EIDOLON_RT_DEMAND
static _Alignas(PAGE) uint64_t codec_pt[512];
static _Alignas(PAGE) uint8_t codec_rx[CODEC_RX*PAGE],codec_stack[CODEC_STACK*PAGE],
    codec_in[CODEC_INPUT*PAGE],codec_out[OC_MAX];
static void codec_map(uint64_t virt,uint8_t *phys,unsigned count,uint64_t flags) {
    for(unsigned i=0;i<count;i++) codec_pt[((virt>>12)&511)+i]=(uintptr_t)(phys+i*PAGE)|P|US|flags;
}
#else
_Static_assert(OC_MAX%PAGE==0 && 1+CODEC_RX+CODEC_STACK+CODEC_INPUT+CODEC_OUTPUT==FP_NATIVE_CODEC_FRAMES,
               "codec reservation matches isolated working pages");
static unsigned codec_pages(size_t n) { return (unsigned)((n+PAGE-1)/PAGE); }
static void codec_region(fp_pool *p,fp_lease *l,uint64_t *pt,uint64_t va,unsigned count,
                         const uint8_t *src,size_t n,uint64_t flags) {
    for(unsigned i=0;i<count;i++) {
        uint8_t *page=fp_map(p,l[i]);
        if(!page) eidolon_park();
        if(n) {
            const size_t take=n>PAGE?PAGE:n;
            bytes(page,src,take); src+=take; n-=take;
        }
        pt[((va>>12)&511)+i]=(uintptr_t)page|P|US|flags;
    }
}
#endif
int gu_codec(unsigned mode,const uint8_t *encoded,size_t n,uint8_t *out,size_t want) {
    size_t rx=(uintptr_t)gu_codec_blob_end-(uintptr_t)gu_codec_blob;
    if(!rx || rx>CODEC_RX*PAGE || n>OC_ENCODED_MAX || want>OC_MAX) return OC_FORMAT;
#ifdef EIDOLON_RT_DEMAND
    fp_pool *p=frame_seed_pool();
    const unsigned code=codec_pages(rx), input=codec_pages(n), output=codec_pages(want);
    const unsigned out_start=1+code+CODEC_STACK+input, count=out_start+output;
    fp_lease l[FP_NATIVE_CODEC_FRAMES];
    uint64_t codec_owner=0;
    /* This sibling budget can admit a decode while the suspended Luau
       caller retains its entire reservation. Nothing is mapped on refusal. */
    if(!p || !fp_open_incarnation(p,FRAME_SEED_CODEC_PARENT,FP_NATIVE_CODEC_FRAMES,
                                   FP_NATIVE_CODEC_FRAMES,count,&codec_owner,l)) {
        serial_write("EIDOLON_CODEC_REFUSED backing\n");
        return OC_MEMORY;
    }
    uint64_t *codec_pt=(uint64_t *)(void *)fp_map(p,l[0]);
    if(!codec_pt) eidolon_park();
    codec_region(p,l+1,codec_pt,GU_CODE,code,gu_codec_blob,rx,0);
    codec_region(p,l+1+code,codec_pt,GU_STACK,CODEC_STACK,0,0,RW|NX);
    codec_region(p,l+1+code+CODEC_STACK,codec_pt,OC_IN,input,encoded,n,NX);
    codec_region(p,l+out_start,codec_pt,OC_OUT,output,0,0,RW|NX);
#else
    bytes(codec_rx,gu_codec_blob,rx);
    clear(codec_pt,sizeof(codec_pt)); clear(codec_stack,sizeof(codec_stack));
    clear(codec_in,sizeof(codec_in)); clear(codec_out,sizeof(codec_out));
    bytes(codec_in,encoded,n);
    codec_map(GU_CODE,codec_rx,(unsigned)((rx+PAGE-1)/PAGE),0);
    codec_map(GU_STACK,codec_stack,CODEC_STACK,RW|NX);
    codec_map(OC_IN,codec_in,(unsigned)((n+PAGE-1)/PAGE),NX);
    codec_map(OC_OUT,codec_out,(unsigned)((want+PAGE-1)/PAGE),RW|NX);
#endif

    /* Use the resident codec/broker tables, not a native caller's private
       CR3. On compatibility builds, hide the shared low user subtree. */
    uint64_t caller_low=pdpt[1],caller_high=up[1];
    pdpt[1]&=~(uint64_t)US; /* includes native image and arenas */
    up[1]=(uintptr_t)codec_pt|P|RW|US;
    gu_thread job;
    clear(&job,sizeof(job));
    job.fx[0]=0x7f; job.fx[1]=3; job.fx[24]=0x80; job.fx[25]=0x1f;
    job.regs.rip=GU_CODE; job.regs.rsp=GU_STACK_END-8;
    job.regs.cs=0x23; job.regs.ss=0x1b; job.regs.flags=0x202;
    job.regs.rdi=mode; job.regs.rsi=n; job.regs.rdx=want;
#if EIDOLON_PKG_TEST
    job.regs.rcx=codec_spin; codec_spin=0;
#endif
    unsigned ticks=8000000;
    int rc=OC_TRAP;
    apic[0x320/4]=64;
    for(;;) {
        apic[0x380/4]=ticks;
        gu_resume(&job,(uintptr_t)pml4);
        ticks=apic[0x390/4]; apic[0x380/4]=0;
        if(job.regs.vec==64) {
            apic[0xb0/4]=0;
            rc=OC_TIMER;
            break;
        }
        const int interrupted=gk_irq_exit(job.regs.vec); /* always EOI */
        if(!ticks || interrupted) {
            if(!ticks) ticks=1;
            continue;
        }
        if(job.regs.vec==128 && job.regs.rax==OC_FINISH)
            rc=job.regs.rdx==UINT64_MAX?OC_FORMAT:job.regs.rdx!=want?OC_LENGTH:OC_OK;
        break;
    }
    pdpt[1]=caller_low; up[1]=caller_high;
    /* An invalid result cannot leave a prefix in the caller's buffer. */
#ifdef EIDOLON_RT_DEMAND
    if(rc==OC_OK) for(unsigned i=0;want;i++) {
        const size_t take=want>PAGE?PAGE:want;
        bytes(out,fp_physical(p,l[out_start+i].index),take);
        out+=take; want-=take;
    }
    /* Restoring host CR3 flushed guest translations and the supervisor
       root no longer references this codec leaf. Reclaim on every exit. */
    clear(codec_pt,PAGE);
    __asm__ volatile("":::"memory");
    for(unsigned i=0;i<count;i++)
        if(!fp_unmapped(p,l[i]) || !fp_retire(p,l[i])) eidolon_park();
    if(!fp_scrub_many(p,codec_owner,l,count) || !fp_close_budget(p,codec_owner) ||
       !fp_drop_incarnation(p,codec_owner)) eidolon_park();
#else
    if(rc==OC_OK) bytes(out,codec_out,want);
#endif
    if(rc==OC_TIMER) serial_write("EIDOLON_CODEC_REVOKED timer\n");
    else if(rc==OC_LENGTH) serial_write("EIDOLON_CODEC_REJECTED length\n");
    else if(rc==OC_TRAP) serial_write("EIDOLON_CODEC_REVOKED trap\n");
    return rc;
}
#endif
#ifndef EIDOLON_BROKER
static int console_echo=1;
#endif
/* One input byte from the keyboard (including the rest of a decoded key
   sequence) or the serial line, or -1. */
static int input_byte(void) {
#ifdef EIDOLON_GUEST_NATIVE
    const int key=console_key();
    if(key>=0) return key;
#endif
    if(x86_in8(0x3fd)&1) return x86_in8(0x3f8);
    return -1;
}
/* A launch's deadline while it waits for input (0: none). A wait for a line
   or a key ends when it passes, so blocking input cannot outlive the time
   budget; the worker then reports the timeout. */
enum { INPUT_EXPIRED=0x100 };
#ifdef EIDOLON_GUEST_NATIVE
static int input_expired(void) {
    return worker_sandbox.input_deadline_ns && boot_clock.calibrated &&
           clk_monotonic_ns(&boot_clock)>=worker_sandbox.input_deadline_ns;
}
#else
static int input_expired(void) { return 0; }
#endif
#ifdef EIDOLON_GUEST_NATIVE
/* Nothing to read: draw what was printed, then sleep until an interrupt
   if every input source can raise one, otherwise spin politely. The check
   and the HLT run with interrupts off, and STI's one-instruction shadow
   covers the HLT, so an interrupt in between still wakes it. */
#ifdef EIDOLON_AP_EXEC
static int background_tick(void);
static void background_idle(void);
#endif
static void input_idle(void) {
    console_flush();
#ifdef EIDOLON_AP_EXEC
    if(background_tick()) { background_idle(); return; }
#endif
    if(irq_idle && !(x86_in8(0x3fd)&1) && !console_input_pending()) {
        /* A pending deadline needs a timed wake to be noticed. */
        if(console_usb_keyboard() || worker_sandbox.input_deadline_ns) timed_sleep();
        else __asm__ volatile("sti; hlt; cli":::"memory");
    }
    else __asm__ volatile("pause");
}
#endif
static unsigned serial_input(void) {
    for(;;) {
        const int c=input_byte();
        if(c>=0) return (unsigned)c;
        if(input_expired()) return INPUT_EXPIRED;
#ifdef EIDOLON_GUEST_NATIVE
        input_idle();
#else
        __asm__ volatile("pause");
#endif
    }
}

static uint64_t serial_clock(void) {
    uint32_t lo,hi;
    __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
    return ((uint64_t)hi<<32)|lo;
}

/* Q35/PC PIT channel 2: two 50 ms one-shots on the fixed 1.193182 MHz
   clock. Leave the scheduler's APIC timer and PIT IRQ0 alone. The TSC
   guard is only for a missing/stalled PIT, not the normal time source. */
static int escape_byte(void) {
    int ready=input_byte();
    if(ready>=0) return ready;
    const unsigned port=0x61, count=59659;
    const uint8_t saved=x86_in8(port)&3;
    const uint64_t start=serial_clock();
    int result=-1;
    for(unsigned half=0;half<2;half++) {
        x86_out8(port,0); /* Gate low and disconnect the speaker. */
        x86_out8(0x43,0xb0); /* Channel 2, lo/hi count, mode 0. */
        x86_out8(0x42,(uint8_t)count);
        x86_out8(0x42,(uint8_t)(count>>8));
        x86_out8(port,1);
        while(!(x86_in8(port)&0x20)) {
            if((ready=input_byte())>=0) { result=ready; goto done; }
            if(serial_clock()-start>=UINT64_C(2000000000)) goto done;
            __asm__ volatile("pause");
        }
    }
done:
    x86_out8(port,saved);
    return result;
}

static int escape_key(void) {
    int c=escape_byte();
    if(c=='[' || c=='O') { /* CSI or SS3: parameters/intermediates then final. */
        do { c=escape_byte(); } while(c>=0x20 && c<0x40);
        if(c>=0x40 && c<=0x7e) return -1;
    } else if(c==']' || c=='P' || c=='_' || c=='^' || c=='X') {
        /* Terminal string: discard through ST or BEL without echoing it. */
        int prev=0;
        while((c=escape_byte())>=0 && c!='\r' && c!='\n') {
            if(c==7 || (prev==27 && c=='\\')) return -1;
            prev=c;
        }
    } else if(c>=0x20 && c<=0x7e) return -1; /* Alt + printable. */
    return c; /* Preserve a delimiter or ordinary control key. */
}

/* Number of bytes in a complete scalar, 0 for an incomplete prefix, and
   -1 for a malformed leading byte. Excludes overlongs, surrogates, > U+10FFFF. */
static int utf8_unit(const char *p,unsigned n) {
    unsigned c=(uint8_t)p[0];
    if(c<0x80) return 1;
    unsigned want=c>=0xc2 && c<=0xdf?2:c>=0xe0 && c<=0xef?3:c>=0xf0 && c<=0xf4?4:0;
    if(!want) return -1;
    for(unsigned i=1;i<n && i<want;i++) {
        unsigned b=(uint8_t)p[i];
        unsigned lo=i==1 && c==0xe0?0xa0:i==1 && c==0xf0?0x90:0x80;
        unsigned hi=i==1 && c==0xed?0x9f:i==1 && c==0xf4?0x8f:0xbf;
        if(b<lo || b>hi) return -1;
    }
    return n<want?0:(int)want;
}

static int unsupported_byte(unsigned c) { return c!='\t' && (c<32 || c>126); }
static void editor_hex(unsigned c) {
    static const char digits[]="0123456789ABCDEF";
    (void)serial_put_checked((uint8_t)digits[c>>4]);
    (void)serial_put_checked((uint8_t)digits[c&15]);
}

static int editor_invisible(const char *p,int len) {
    unsigned cp=(uint8_t)p[0]&((1u<<(7-len))-1);
    for(int i=1;i<len;i++) cp=(cp<<6)|((uint8_t)p[i]&63);
    unsigned lo=0,hi=sizeof(console_invisible)/sizeof(console_invisible[0]);
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(cp<console_invisible[mid][0]) hi=mid;
        else if(cp>console_invisible[mid][1]) lo=mid+1;
        else return 1;
    }
    return 0;
}

static unsigned editor_echo(const char *b,unsigned at,unsigned n,int final) {
    while(at<n) {
        unsigned c=(uint8_t)b[at];
        if(!unsupported_byte(c)) {
            (void)serial_put_checked((uint8_t)c);
            ++at; continue;
        }
        int len=utf8_unit(b+at,n-at);
        if(!len && !final) break;
        serial_write("\033[7m");
        if(len>1 && !editor_invisible(b+at,len)) {
            for(int j=0;j<len;j++) (void)serial_put_checked((uint8_t)b[at++]);
        } else {
            serial_write("<");
            for(int j=0;j<(len>1?len:1);j++) {
                if(j) serial_write(" ");
                editor_hex((uint8_t)b[at++]);
            }
            serial_write(">");
        }
        serial_write("\033[0m");
    }
    return at;
}

/* Save the insertion point after the prompt, so redraw handles real tabs
   and terminal-dependent UTF-8 character widths without guessing columns. */
static unsigned editor_redraw(const char *b,unsigned n) {
    serial_write("\033[u\033[J");
    return editor_echo(b,0,n,0);
}

static void editor_position(unsigned pos) {
    char decimal[12];
    unsigned n=sizeof(decimal)-1;
    decimal[n]=0;
    do { decimal[--n]=(char)('0'+pos%10); pos/=10; } while(pos);
    serial_write(decimal+n);
}

/* Reprint the prompt and the retained line after a refused Enter. */
static unsigned editor_resume(const char *b,unsigned n,const char *prompt,int *finalized) {
    serial_write(prompt); serial_write("\033[s");
    unsigned shown=editor_echo(b,0,n,0);
    *finalized=shown<n;
    return *finalized?editor_echo(b,shown,n,1):shown;
}

/* Interactive editing never submits anything but the displayed line. At the
   limit each further key rings the bell and is counted, not inserted. Enter
   then refuses the line, so a terminal paste whose tail did not fit cannot
   run as a truncated prefix; Backspace, DEL or Ctrl-U shows the user has
   edited the line and clears the count. */
static unsigned edit_line(char *b,unsigned cap,const char *prompt,int *skip_lf) {
    unsigned n=0, shown=0, refused=0;
    int finalized=0;
    serial_write("\033[s");
    for(;;) {
        int c=(int)serial_input();
        if(c==INPUT_EXPIRED) { serial_write("\n"); b[0]=0; return GU_LINE_REJECTED(cap); }
        if(*skip_lf) { *skip_lf=0; if(c=='\n') continue; }
        if(c==27) {
            (void)serial_put_checked('\a');
            c=escape_key();
            if(c<0) continue;
        }
        if(c=='\r' || c=='\n') {
            *skip_lf=c=='\r';
            (void)editor_echo(b,shown,n,1);
            unsigned bad=0;
            while(bad<n && !unsupported_byte((uint8_t)b[bad])) ++bad;
            if(bad<n) {
                int len=utf8_unit(b+bad,n-bad);
                (void)serial_put_checked('\a');
                serial_write("\ninput not submitted: unsupported bytes ");
                for(int j=0;j<(len>1?len:1);j++) {
                    if(j) serial_write(" ");
                    serial_write("0x"); editor_hex((uint8_t)b[bad+(unsigned)j]);
                }
                serial_write(" at byte "); editor_position(bad+1);
                serial_write(" (printable ASCII only)\n");
                shown=editor_resume(b,n,prompt,&finalized);
                continue;
            }
            if(refused) {
                (void)serial_put_checked('\a');
                serial_write("\ninput not submitted: ");
                editor_position(refused);
                serial_write(refused==1?" byte":" bytes");
                serial_write(" past the ");
                editor_position(cap-1);
                serial_write("-byte limit ");
                serial_write(refused==1?"was":"were");
                serial_write(" not inserted; edit the line or press Ctrl-U\n");
                shown=editor_resume(b,n,prompt,&finalized);
                continue;
            }
            serial_write("\n"); b[n]=0;
            return n;
        }
        if(c==21) { n=0; refused=0; finalized=0; shown=editor_redraw(b,n); continue; }
        if(c==8 || c==127) {
            refused=0;
            if(n) {
                unsigned at=0,last=0;
                while(at<n) {
                    last=at;
                    int len=utf8_unit(b+at,n-at);
                    at+=len>1?(unsigned)len:1u;
                }
                n=last; finalized=0; shown=editor_redraw(b,n);
            }
            continue;
        }
        if(c=='\t') {
            unsigned i=0;
            while(i<n && (b[i]==' ' || b[i]=='\t')) ++i;
            if(i!=n) { (void)serial_put_checked('\a'); continue; }
        }
        if(n==cap-1) {
            (void)serial_put_checked('\a');
            if(refused!=~0u) ++refused;
            continue;
        }
        b[n++]=(char)c;
        shown=finalized?editor_redraw(b,n):editor_echo(b,shown,n,0);
        finalized=0;
    }
}

#if !defined(EIDOLON_BROKER)
static const char *line_prompt(uint64_t hint) {
    switch(hint) {
    case GU_PROMPT_NATIVE_LUAU: return "luau> ";
    case GU_PROMPT_CONTINUE: return "...> ";
    case GU_PROMPT_NATIVE_VM: return "luau-native> ";
    case GU_PROMPT_NATIVE_PROBE: return "native> ";
    case GU_PROMPT_GLIBC: return "eid> ";
    default: return "eid-c> ";
    }
}
#endif

/* Return cap for overflow (legacy bounded prefix), or cap+1 for an
   unsupported byte (empty buffer). Both results consume the whole line.
   The interactive editor returns neither: it keeps a refused line open.
   Report bad bytes here so every controller and worker input path agrees. */
static unsigned line(char *b,unsigned cap,int echo,int literal,const char *prompt) {
    static int skip_lf;
    if(prompt) serial_write(prompt);
    if(echo && !literal) return edit_line(b,cap,prompt,&skip_lf);
    unsigned n=0, unsupported=256;
    int long_line=0;
    while(1) {
        unsigned c=serial_input();
        if(c==INPUT_EXPIRED) { serial_write("\n"); b[0]=0; return GU_LINE_REJECTED(cap); }
        if(skip_lf) { skip_lf=0; if(c=='\n') continue; }
        if(c=='\r' || c=='\n') {
            skip_lf=c=='\r';
            if(echo) serial_write("\n");
            if(unsupported!=256) {
                b[0]=0;
                serial_write("input rejected: unsupported byte 0x");
                serial_hex_width(unsupported,2);
                serial_write(" (printable ASCII only)\n");
                return GU_LINE_REJECTED(cap);
            }
            b[n]=0; return long_line?cap:n;
        }
        if(unsupported!=256) continue;
        if(!literal && (c==8 || c==127)) {
            if(n && !long_line) {
                --n;
                if(echo) serial_write("\b \b");
            }
            continue;
        }
        if((c<32 || c>126) && !(literal && c=='\t')) {
            unsupported=c;
            if(!long_line && echo) (void)serial_put_checked('\a');
            continue;
        }
        if(long_line) continue;
        if(n<cap-1) {
            b[n++]=(char)c;
            if(echo) (void)serial_put_checked((uint8_t)c);
        } else {
            long_line=1;
            if(echo) (void)serial_put_checked('\a');
        }
    }
}
#ifdef EIDOLON_BROKER
unsigned b_line(char *b) { return line(b,GU_LINE_BYTES,0,0,0); }
#endif
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
#ifdef EIDOLON_BROKER_CLIENT_LEASES
#ifdef EIDOLON_NATIVE_BROKER
static uint64_t b_incarnation=FRAME_SEED_BROKER_BASE+4;
#else
static uint64_t b_incarnation=4;
#endif
static void b_frame_notice(const char *event,uint64_t owner,unsigned count) {
    serial_write(event); serial_write(" owner="); serial_hex(owner);
    serial_write(" pages=");
    if(count>=10) serial_write("1");
    char digit[2]={(char)('0'+count%10),0};
    serial_write(digit); serial_write("\n");
}
void b_stop(b_task *t) {
    if(!t->mail) return;
    fp_pool *p=frame_seed_pool();
#ifdef EIDOLON_NATIVE_BROKER
    const unsigned count=B_TASK_RX+t->image_pages;
    t->image_pages=0;
#else
    const unsigned count=B_TASK_FRAMES;
#endif
    t->mail=0;
    for(unsigned i=0;i<count;i++)
        if(!fp_retire(p,t->leases[i])) eidolon_park();
    if(!fp_scrub_many(p,t->frame_owner,t->leases,count) ||
       !fp_close_budget(p,t->frame_owner)) eidolon_park();
    b_frame_notice("EIDOLON_BROKER_FRAMES_RETURN",t->frame_owner,count);
}
static int b_task_backing(b_task *t,unsigned count) {
    fp_pool *p=frame_seed_pool();
    if(!p) return 0;
    b_stop(t);
    if(t->frames_started) {
        if(b_incarnation>=FRAME_SEED_NVME_OWNER-1 ||
           !fp_renew_root(p,t->frame_owner,b_incarnation+1)) return 0;
        t->frame_owner=++b_incarnation;
    }
    t->frames_started=1;
    if(!fp_take_many(p,t->frame_owner,count,t->leases)) {
        if(!fp_close_budget(p,t->frame_owner)) eidolon_park();
        return 0;
    }
    t->mail=fp_physical(p,t->leases[0].index);
    if(!t->mail) eidolon_park();
    b_frame_notice("EIDOLON_BROKER_FRAMES_TAKE",t->frame_owner,count);
    return 1;
}
static uint64_t b_page_address(unsigned i) {
    return i<2?GU_MAIL+i*PAGE:GU_STACK+(i-2)*PAGE;
}
#endif
#ifdef EIDOLON_NATIVE_BROKER
int b_start(b_task *t,const uint8_t *image,size_t size) {
    if(!size || size>FP_NATIVE_BROKER_CODE_FRAMES*PAGE) return 0;
    const unsigned n=(unsigned)((size+PAGE-1)/PAGE);
    if(!b_task_backing(t,B_TASK_RX+n)) return 0;
    t->image_pages=n;
    fp_pool *p=frame_seed_pool();
    for(unsigned i=0;i<n;i++) {
        const size_t copy=size<PAGE?size:PAGE;
        fp_lease l=t->leases[B_TASK_RX+i];
        uint8_t *page=fp_physical(p,l.index);
        if(!page) eidolon_park();
        /* Only the resident alias writes a fresh frame, before its RX PTE
           exists. Frame grants have already scrubbed the tail. */
        bytes(page,image,copy);
        size-=copy;
        if(size) image+=PAGE;
    }
    clear(&t->frame,sizeof(t->frame));
    clear(t->fx,sizeof(t->fx));
#else
void b_start(b_task *t) {
#ifdef EIDOLON_BROKER_CLIENT_LEASES
    if(!b_task_backing(t,B_TASK_FRAMES)) eidolon_park();
    clear(&t->frame,sizeof(t->frame));
    clear(t->fx,sizeof(t->fx));
#else
    clear(t,sizeof(*t));
#endif
#endif
    t->frame.rip=GU_CODE; t->frame.rsp=GU_STACK_END-8;
    t->frame.cs=0x23; t->frame.ss=0x1b; t->frame.flags=0x202;
    t->fx[0]=0x7f; t->fx[1]=3; t->fx[24]=0x80; t->fx[25]=0x1f;
#ifdef EIDOLON_NATIVE_BROKER
    return 1;
#endif
}
#ifdef EIDOLON_NATIVE_BROKER
int b_enter(b_task *t,unsigned *remaining) {
#else
int b_enter(b_task *t,uint8_t *rx,unsigned n,unsigned *remaining) {
#endif
    if(!*remaining) return 64;
    /* Separate physical stacks/mailboxes and RX images, one active mapping.
       gu_resume switches CR3 (PCID not enabled by the existing profile). */
#ifdef EIDOLON_NATIVE_BROKER
    /* One independent, leased high leaf table for this slot; the
       supervisor-owned parent maps it only while this task is running. */
    fp_pool *p=frame_seed_pool();
    const unsigned n=t->image_pages;
    if(!t->mail || !n || n>FP_NATIVE_BROKER_CODE_FRAMES) eidolon_park();
    uint64_t *broker_pt=(uint64_t *)(void *)fp_map(p,t->leases[B_TASK_PT]);
    if(!broker_pt) eidolon_park();
    const uint64_t caller_low=pdpt[1], caller_high=up[1];
    pdpt[1]&=~(uint64_t)US;
    up[1]=(uintptr_t)broker_pt|P|RW|US;
    for(unsigned i=0;i<n;i++) {
        uint8_t *page=fp_map(p,t->leases[B_TASK_RX+i]);
        if(!page) eidolon_park();
        broker_pt[((GU_CODE>>12)&511)+i]=(uintptr_t)page|P|US;
    }
#else
    map_user(GU_CODE,rx,n,0);
    for(unsigned i=n;i<4;i++) pages[((GU_CODE>>12)&511)+i]=0;
#endif
#ifdef EIDOLON_BROKER_CLIENT_LEASES
#ifndef EIDOLON_NATIVE_BROKER
    fp_pool *p=frame_seed_pool();
    if(!t->mail) eidolon_park();
#endif
    for(unsigned i=0;i<B_TASK_FRAMES;i++) {
        uint8_t *page=fp_map(p,t->leases[i]);
        if(!page) eidolon_park();
#ifdef EIDOLON_NATIVE_BROKER
        broker_pt[(b_page_address(i)>>12)&511]=(uintptr_t)page|P|US|RW|NX;
#else
        map_user(b_page_address(i),page,1,RW|NX);
#endif
    }
#else
    map_user(GU_MAIL,t->mail,2,RW|NX);
    map_user(GU_STACK,t->stack,4,RW|NX);
#endif
    gu_thread context;
    bytes(&context.regs,&t->frame,sizeof(t->frame));
    bytes(context.fx,t->fx,sizeof(t->fx));
    context.fs_base=0;
    apic[0x320/4]=64;
    /* The supervisor supplies the remaining time for this input/request.
       On expiry, drain the physical timer before switching tasks. */
    unsigned ticks=*remaining;
    int expired=0;
    for(;;) {
        apic[0x380/4]=ticks;
        gu_resume(&context,(uintptr_t)pml4);
        ticks=apic[0x390/4];
        apic[0x380/4]=0;
        if(context.regs.vec==64) { apic[0xb0/4]=0; expired=1; break; }
        const int interrupted=gk_irq_exit(context.regs.vec);
        if(!ticks) expired=1;
        if(!expired && !interrupted) break;
        if(expired) ticks=1; /* drain only; no software trap is accepted after expiry */
    }
    bytes(&t->frame,&context.regs,sizeof(t->frame));
    bytes(t->fx,context.fx,sizeof(t->fx));
#ifdef EIDOLON_NATIVE_BROKER
    /* gu_resume returned on host CR3. These PTEs are non-global and
       platform() refuses PCID. Remove the leaf and its mappings before
       acknowledging CPU detach; b_stop can then retire the whole slot. */
    pdpt[1]=caller_low; up[1]=caller_high;
    for(unsigned i=0;i<n;i++) broker_pt[((GU_CODE>>12)&511)+i]=0;
#endif
#ifdef EIDOLON_BROKER_CLIENT_LEASES
    for(unsigned i=0;i<B_TASK_FRAMES;i++)
#ifdef EIDOLON_NATIVE_BROKER
        broker_pt[(b_page_address(i)>>12)&511]=0;
#else
        pages[(b_page_address(i)>>12)&511]=0;
#endif
    __asm__ volatile("" ::: "memory");
#ifdef EIDOLON_NATIVE_BROKER
    const unsigned count=B_TASK_RX+n;
#else
    const unsigned count=B_TASK_FRAMES;
#endif
    for(unsigned i=0;i<count;i++)
        if(!fp_unmapped(p,t->leases[i])) eidolon_park();
#endif
    *remaining=expired?0:ticks;
    return expired?64:(int)t->frame.vec;
}
#ifdef EIDOLON_FRAME_FIXTURE
#define FP_WINDOW (GU_MAIL+2*PAGE)
#define FP_INPUT (FP_WINDOW+PAGE)
_Static_assert(FP_INPUT+PAGE<=GU_STACK-PAGE && FP_BYTES==PAGE &&
               FP_INPUT/(512*PAGE)==FP_WINDOW/(512*PAGE),"fixture mapping bounds");
/* Single vCPU, non-global PTEs, no PCID: gu_resume restores host CR3
   before returning, flushing guest translations before either receipt. */
static int frame_step(b_task *t,uint64_t owner,uint8_t *rx,fp_pool *pool,
                      fp_lease output,unsigned fill,fp_lease input,uint64_t loan) {
    const unsigned dst=(FP_WINDOW>>12)&511, src=(FP_INPUT>>12)&511;
    uintptr_t cr4;
    __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
    if((cr4&(1u<<17)) || pages[dst] || pages[src] || output.owner!=owner ||
       output.index>=pool->frames || (uintptr_t)fp_physical(pool,output.index)>IDENTITY_LIMIT-PAGE ||
       (loan && (input.index>=pool->frames || input.index==output.index ||
                 (uintptr_t)fp_physical(pool,input.index)>IDENTITY_LIMIT-PAGE))) return -1;
    uint8_t *physical=fp_map(pool,output);
    if(!physical) return -1;
    if(loan) {
        const uint8_t *source=fp_loan_map(pool,input,owner,loan);
        if(!source) { fp_unmapped(pool,output); return -1; }
        map_user(FP_INPUT,source,1,NX);
    }
    map_user(FP_WINDOW,physical,1,RW|NX);
    t->frame.rip=GU_CODE;
    t->frame.rdi=FP_WINDOW;
    t->frame.rsi=loan?FP_INPUT:FP_WINDOW;
    t->frame.rax=fill&255u;
    unsigned ticks=B_CPU_TICKS;
    int vector=b_enter(t,rx,1,&ticks);
    pages[src]=pages[dst]=0;
    __asm__ volatile("" ::: "memory");
    int output_done=fp_unmapped(pool,output);
    int input_done=!loan || fp_loan_unmapped(pool,input,owner,loan);
    if(!output_done || !input_done || vector!=128 || t->frame.rax>255) return -1;
    return (int)t->frame.rax;
}
int b_frame_step(b_task *t,uint64_t owner,uint8_t *rx,fp_pool *pool,fp_lease l,unsigned fill) {
    return frame_step(t,owner,rx,pool,l,fill,(fp_lease){0},0);
}
int b_frame_loan_step(b_task *t,uint64_t owner,uint8_t *rx,fp_pool *pool,
                      fp_lease output,unsigned mask,fp_lease input,uint64_t token) {
    return token?frame_step(t,owner,rx,pool,output,mask,input,token):-1;
}
#endif
#endif /* broker runner */
#ifdef EIDOLON_BROKER
void efs_fixture(efs_device d,const uint8_t id[16]) {
    if(!platform()) { serial_write("EIDOLON_GUEST_SETUP_FAIL\n"); eidolon_park(); }
    b_run(d,id);
}
#else
static int equals(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
#ifdef EIDOLON_NATIVE_BROKER_FS
static void workspace_close(gu_sandbox *sandbox) {
    if(sandbox->workspace_snapshot) (void)efs_lease_close(&fs,sandbox->workspace_snapshot);
    sandbox->workspace_snapshot=0;
}
#endif
/* A worker's last output byte was not a newline. Resident lines that
   follow (denials, revocations, exits) must start on their own row, so a
   program's text never fuses with an EIDOLON_* line a reader parses. */
#ifdef EIDOLON_AP_EXEC
static int worker_output_line(gu_sandbox *sandbox) {
    launch_state *l=&sandbox->launch;
    int ok=1;
    for(unsigned i=0;i<l->out_line_n;i++)
        if(!serial_put_checked(l->out_line[i])) { ok=0; break; }
    l->out_line_n=0;
    return serial_put_checked('\n') && ok;
}
#endif
static void worker_line_end(gu_sandbox *sandbox) {
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.detached && sandbox->launch.out_line_n) {
        (void)worker_output_line(sandbox);
        return;
    }
#endif
    if(sandbox->output_mid_line) { serial_write("\n"); sandbox->output_mid_line=0; }
}
#if defined(EIDOLON_NATIVE_BROKER_FS) || defined(EIDOLON_LAUNCH_RESIDENT)
static size_t dir_name_length(const char *s) {
    size_t n=0;
    while(n<EI_PATH && s[n]) ++n;
    return n==EI_PATH?0:n;
}
/* A directory name is always relative and strictly canonical. EFS also
 * validates the composed path; no path normalization or link traversal. */
static int dir_child(const char *anchor,const char *name,size_t len,char out[EFS_PATH]) {
    const size_t base=dir_name_length(anchor);
    if(!base || !len || base+1+len>=EFS_PATH) return 0;
    for(size_t i=0,start=0;i<=len;i++) {
        unsigned c=i==len?'/':(unsigned char)name[i];
        if(c=='/') {
            size_t n=i-start;
            if(!n || (name[start]=='.' && (n==1 || (n==2 && name[start+1]=='.')))) return 0;
            start=i+1;
        } else if(c<33 || c>126 || c==92) return 0;
    }
    bytes(out,anchor,base); out[base]='/';
    bytes(out+base+1,name,len); out[base+1+len]=0;
    return 1;
}
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
#if EIDOLON_LAUNCH_TEST
static unsigned launch_fixture_payload_fail,launch_payload_reads;
#endif
_Static_assert(GU_LAUNCH_CAPS_MAX>=6+GU_LAUNCH_FILES_MAX+GU_LAUNCH_DIRS_MAX+GU_LAUNCH_WRITES_MAX,
               "capability table fits every grant");
_Static_assert(GU_DIR_NAME_MAX==EFS_PATH,"a listed name always fits an entry");
_Static_assert(GU_LAUNCH_MEMORY_MAX==GU_RT_WINDOW_END-GU_ANON_LOW,"launch memory cap is what a program can map");
_Static_assert(EIDOLON_IMAGE_CEILING<=GU_RT_WINDOW_BASE,"the seed keeps the kernel image below the program range");
typedef struct {
    uint64_t serial, maps_denied;
    unsigned status, generation;
    const char *reason;
} launch_receipt;
static launch_receipt launch_receipts[GU_LAUNCH_RECEIPTS];
static uint64_t launch_serial;
#ifdef EIDOLON_MODEL_LINK
#include "model_link.inc"
_Static_assert(GU_LAUNCH_CAPS_MAX>=7+GU_LAUNCH_FILES_MAX+GU_LAUNCH_DIRS_MAX+GU_LAUNCH_WRITES_MAX,
               "capability table fits the model grant");
#endif
static int launch_allowed(gu_sandbox *sandbox,uint64_t kind) {
    return !sandbox->launch.active || (sandbox->launch.granted&kind)!=0;
}
#define LAUNCH_ALLOWED(sandbox,kind) launch_allowed(sandbox,kind)
static void launch_denied(gu_sandbox *sandbox,const char *what,const char *capability) {
    worker_line_end(sandbox);
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_LAUNCH_DENIED op="); serial_write(what);
    serial_write(" capability="); serial_write(capability); serial_write("\n");
    KLOG_END();
}
#ifdef EIDOLON_BUILD_HANDOFF
enum { HANDOFF_BUILD=1, HANDOFF_TRIAL=2 };
static uint64_t handoff_trial_read(uint64_t,uint64_t,uint64_t,gu_mail *);
static uint64_t handoff_trial_write(uint64_t,uint64_t,uint64_t,gu_mail *);
static uint64_t handoff_stage(uint64_t,uint64_t,uint64_t,uint64_t,const gu_mail *);
#endif
static uint64_t launch_read(gu_sandbox *sandbox,uint64_t handle,uint64_t offset,uint64_t n,gu_mail *m) {
    if(!handle || !n || n>EI_DATA) return 0;
#ifdef EIDOLON_BUILD_HANDOFF
    if(sandbox->launch.handoff_mode==HANDOFF_TRIAL)
        return (sandbox->launch.granted&GU_CAP_FILE_READ)?handoff_trial_read(handle,offset,n,m):0;
#endif
    for(unsigned i=0;i<sandbox->launch.nfiles;i++) {
        if(sandbox->launch.files[i].handle!=handle) continue;
        size_t got=0;
        if(efs_lease_read(&fs,sandbox->launch.files[i].lease,offset,m->q.bytes,(size_t)n,&got)!=EFS_OK) return 0;
        /* Success and length are separate, so a read at the end of the
           file (0 bytes) is not mistaken for a refusal. */
        m->q.n=(unsigned)got;
        return 1;
    }
    launch_denied(sandbox,"read","file");
    return 0;
}
/* A read-only directory grant names a directory by its stable identity and
   binding, resolved once at launch. Every use rechecks both, so a replaced
   or moved directory ends the grant's reach instead of following the name.
   Listing reads the current committed generation; a file opened through
   the grant is pinned (leased) when it is opened. A path operand is
   relative and canonical: no "." or "..", no empty component. */
#if EIDOLON_LAUNCH_TEST
static unsigned launch_fixture_dir_replace,launch_fixture_dir_move;
static void launch_fixture_publish(const char *done,efs_rc rc) {
    serial_write("EIDOLON_LAUNCH_FIXTURE ");
    serial_write(done);
    serial_write(rc?"-refused\n":"\n");
}
static void launch_replace_opened(const char *path) {
    static const char newer[]="replaced after open\n";
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=efs_replace(&fs,path,newer,sizeof(newer)-1);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    launch_fixture_publish("dir-replaced",rc);
}
static void launch_dir_move(const char *anchor) {
    static const char suffix[]="-moved";
    char moved[EFS_PATH];
    const size_t n=dir_name_length(anchor);
    efs_rc rc=EFS_PATH_ERROR;
    if(n && n+sizeof(suffix)<=EFS_PATH) {
        bytes(moved,anchor,n);
        bytes(moved+n,suffix,sizeof(suffix));
        rc=efs_begin(&fs,"/");
        if(!rc) rc=efs_rename(&fs,anchor,moved);
        if(!rc) rc=efs_commit(&fs,0,0);
        efs_discard(&fs);
    }
    launch_fixture_publish("dir-moved",rc);
}
#endif
static int launch_dir_path(gu_sandbox *sandbox,uint64_t handle,const gu_mail *m,
                           char out[EFS_PATH],int whole) {
    launch_state *l=&sandbox->launch;
    if(!handle || handle!=l->dir.handle) { launch_denied(sandbox,"dir","directory"); return 0; }
    if(efs_directory_current(&fs,l->dir.anchor,&l->dir.target)!=EFS_OK) {
        launch_denied(sandbox,"dir","stale-directory");
        return 0;
    }
    const unsigned n=m->q.n;
    if(!n && whole) {
        bytes(out,l->dir.anchor,dir_name_length(l->dir.anchor)+1);
        return 1;
    }
    if(n>EI_DATA || !dir_child(l->dir.anchor,(const char *)m->q.bytes,n,out)) {
        launch_denied(sandbox,"dir","path");
        return 0;
    }
    return 1;
}
static uint64_t launch_dir_entry(gu_sandbox *sandbox,uint64_t handle,uint64_t index,gu_mail *m) {
    char base[EFS_PATH];
#if EIDOLON_LAUNCH_TEST
    /* Fires on a listing, so a file opened earlier can be read after. */
    if(launch_fixture_dir_move && handle && handle==sandbox->launch.dir.handle) {
        launch_fixture_dir_move=0;
        worker_line_end(sandbox);
        launch_dir_move(sandbox->launch.dir.anchor);
    }
#endif
    if(!launch_dir_path(sandbox,handle,m,base,1)) return 0;
    const size_t bn=dir_name_length(base);
    efs_entry_info e;
    /* Bindings are kept in path order, so a generation lists the same
       entries in the same order every time. */
    for(unsigned i=0;efs_entry(&fs,0,i,&e);i++) {
        size_t n=0;
        while(n<EFS_PATH && e.path[n]) ++n;
        if(n==EFS_PATH || n<=bn+1 || e.path[bn]!='/') continue;
        int direct=1;
        for(size_t j=0;direct && j<bn;j++) direct=e.path[j]==base[j];
        for(size_t j=bn+1;direct && j<n;j++) direct=e.path[j]!='/';
        if(!direct) continue;
        if(index) { --index; continue; }
        gu_dir_entry out;
        clear(&out,sizeof(out));
        out.generation=efs_generation(&fs);
        out.kind=e.kind==EFS_DIR?GU_DIR_DIRECTORY:GU_DIR_FILE;
        out.size=out.kind==GU_DIR_FILE?e.size:0;
        out.name_length=(uint32_t)(n-bn-1);
        bytes(out.name,e.path+bn+1,out.name_length);
        bytes(m->q.bytes,&out,sizeof(out));
        m->q.n=sizeof(out);
        return 1;
    }
    return 0;
}
static uint64_t launch_dir_open(gu_sandbox *sandbox,uint64_t handle,gu_mail *m) {
    launch_state *l=&sandbox->launch;
    char path[EFS_PATH];
    if(!launch_dir_path(sandbox,handle,m,path,0)) return 0;
    unsigned held=0, slot=l->nfiles;
    for(unsigned i=0;i<l->nfiles;i++) {
        if(l->files[i].origin) ++held;
        if(slot==l->nfiles && !l->files[i].handle && !l->files[i].lease) slot=i;
    }
    if(held>=GU_LAUNCH_OPEN_MAX || l->next_handle==UINT64_MAX ||
       (slot==l->nfiles && l->nfiles==GU_LAUNCH_FILES_MAX+GU_LAUNCH_OPEN_MAX)) {
        launch_denied(sandbox,"dir-open","open-limit");
        return 0;
    }
    /* A scoped client never follows a second binding: an alias could name
       the same object from outside the grant. */
    uint64_t lease=0;
    efs_info info;
    if(efs_single_file(&fs,0,path)!=EFS_OK || efs_lease_open(&fs,path,&lease,&info)!=EFS_OK) {
        launch_denied(sandbox,"dir-open","file");
        return 0;
    }
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_dir_replace) {
        launch_fixture_dir_replace=0;
        worker_line_end(sandbox);
        launch_replace_opened(path);
    }
#endif
    l->files[slot].lease=lease;
    l->files[slot].handle=++l->next_handle;
    l->files[slot].origin=handle;
    if(slot==l->nfiles) ++l->nfiles;
    return l->files[slot].handle;
}
static uint64_t launch_close(gu_sandbox *sandbox,uint64_t handle) {
    launch_state *l=&sandbox->launch;
#ifdef EIDOLON_BUILD_HANDOFF
    if(l->handoff_mode==HANDOFF_TRIAL) {
        if(!(l->granted&GU_CAP_FILE_READ) || handle!=l->caps[0].handle) return 0;
        l->granted&=~(uint64_t)GU_CAP_FILE_READ;
        return 1;
    }
#endif
    for(unsigned i=0;handle && i<l->nfiles;i++) {
        if(l->files[i].handle!=handle) continue;
        const uint64_t lease=l->files[i].lease;
        l->files[i].handle=l->files[i].lease=l->files[i].origin=0;
        if(lease) (void)efs_lease_close(&fs,lease);
        return 1;
    }
    launch_denied(sandbox,"close","file");
    return 0;
}
static void serial_dec(uint64_t,unsigned);
/* A write grant names one file by identity. The program never publishes:
   it stages one proposed edit in the sandbox's draft, the same draft a Luau
   capability session uses, and only the controller commits it. */
static uint64_t launch_write(gu_sandbox *sandbox,uint64_t handle,uint64_t offset,uint64_t mode,gu_mail *m) {
#ifdef EIDOLON_BUILD_HANDOFF
    if(sandbox->launch.handoff_mode==HANDOFF_TRIAL)
        return handoff_trial_write(handle,offset,mode,m);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    launch_state *l=&sandbox->launch;
    if(!handle || handle!=l->write.handle) { launch_denied(sandbox,"write","file"); return 0; }
    const unsigned n=m->q.n;
    const uint64_t limit=(uint64_t)UINT32_MAX*4096;
    if(n>EI_DATA || (mode!=GU_WRITE_REPLACE && mode!=GU_WRITE_AT) ||
       (mode==GU_WRITE_AT && (!n || offset>=limit || n>limit-offset))) {
        launch_denied(sandbox,"write","bounds");
        return 0;
    }
    efs_info info;
    if(efs_target_stat(&fs,&l->write.target,&info)!=EFS_OK || !nf_target_writable(&fs,&l->write.target)) {
        launch_denied(sandbox,"write","stale-file");
        return 0;
    }
    clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
    sandbox->file_draft.target=l->write.target;
    if(efs_lineage(&fs,sandbox->file_draft.target.lineage,0)!=EFS_OK) {
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        launch_denied(sandbox,"write","lineage");
        return 0;
    }
    sandbox->file_draft.op=mode==GU_WRITE_AT?EI_CAP_WRITE_AT:EI_CAP_WRITE;
    sandbox->file_draft.offset=mode==GU_WRITE_AT?offset:0;
    bytes(sandbox->file_draft.data,m->q.bytes,n);
    sandbox->file_draft.n=n;
    return 1;
#else
    (void)handle; (void)offset; (void)mode; (void)m;
    launch_denied(sandbox,"write","file");
    return 0;
#endif
}
/* At a normal exit a staged edit is sealed for the controller. Any other
   end goes through fault(), which discards the draft. */
static void launch_seal_write(gu_sandbox *sandbox) {
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(!sandbox->launch.write.handle || !sandbox->file_draft.op || sandbox->file_draft.sealed) return;
    worker_line_end(sandbox);
    KLOG_BEGIN(LOG_STORAGE,LOG_INFO);
    if(!efs_lineage_current(&fs,sandbox->file_draft.target.lineage)) {
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        serial_write("EIDOLON_LAUNCH_DRAFT_DISCARDED reason=lineage\n");
    } else {
        nf_target_digest(sandbox->file_draft.digest,&sandbox->file_draft.target,sandbox->file_draft.op,
                         sandbox->file_draft.offset,sandbox->file_draft.data,sandbox->file_draft.n);
        sandbox->file_draft.sealed=1;
        serial_write("EIDOLON_LAUNCH_DRAFT op=");
        serial_write(sandbox->file_draft.op==EI_CAP_WRITE?"replace":"write-at");
        serial_write(" bytes="); serial_dec(sandbox->file_draft.n,1);
        serial_write("\n");
    }
    KLOG_END();
#else
    (void)sandbox;
#endif
}
static int launch_storage_session(gu_sandbox *sandbox) { return !sandbox->launch.active; }
static int elf_check_read(void *,uint64_t,void *,size_t);
static int launch_payload_reader(void *ctx,uint64_t offset,void *out,size_t n) {
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_payload_fail && ++launch_payload_reads==3) {
        launch_fixture_payload_fail=0;
        return 0;
    }
#endif
    return elf_check_read(ctx,offset,out,n);
}
#else
#define LAUNCH_ALLOWED(sandbox,kind) 1
#define launch_storage_session(sandbox) 1
#endif
#ifdef EIDOLON_GUEST_LUAU
static int resident_prepare(gu_sandbox *sandbox,gu_image_start *image) {
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) {
        const launch_state *l=&sandbox->launch;
        return gu_rt_prepare_read(&sandbox->address_space,l->read,l->ctx,l->size,image,
                                  l->frame_parent,(unsigned)(l->memory_bytes/PAGE),0);
    }
#endif
#if defined(EIDOLON_RT_DEMAND)
    return gu_rt_prepare(&sandbox->address_space,gu_blob_start,(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start,image);
#else
    (void)sandbox;
    return gu_rt_prepare(gu_blob_start,(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start,
                         low[1],pages,user_stack,image)?GU_PREPARE_OK:GU_PREPARE_PLAN;
#endif
}
#ifdef EIDOLON_LAUNCH_RESIDENT
static uint64_t resident_startup(gu_sandbox *sandbox,gu_image_start *image) {
    const gu_startup_spec spec={sandbox->launch.args,sandbox->launch.argc,sandbox->launch.time_ms,sandbox->launch.memory_bytes,
                                sandbox->launch.caps,sandbox->launch.ncaps};
    return gu_rt_startup(SPACE_ARGS(sandbox) &spec,image);
}
#endif
#endif /* EIDOLON_GUEST_LUAU */
static void sandbox_discard(gu_sandbox *sandbox) {
#ifdef EIDOLON_GUEST_LUAU
    sandbox->package_source.view=0;
#endif
#ifdef EIDOLON_GUEST_NATIVE
    (void)sandbox_capture(sandbox,0);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    workspace_close(sandbox);
    clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
    clear(&sandbox->dir_draft,sizeof(sandbox->dir_draft));
#endif
    es_disconnect(&svc,sandbox->owner); sandbox->tx.value=0; sandbox->sealed=0;
}
static inline int launch_expired(gu_sandbox *sandbox) {
#ifdef EIDOLON_LAUNCH_RESIDENT
    return sandbox->launch.active && sandbox->launch.deadline_ns && boot_clock.calibrated &&
           clk_monotonic_ns(&boot_clock)>=sandbox->launch.deadline_ns;
#else
    (void)sandbox;
    return 0;
#endif
}
static void fault(gu_sandbox *sandbox,const char *reason) {
    worker_line_end(sandbox);
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) sandbox->launch.reason=reason;
#endif
    sandbox_discard(sandbox);
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_GUEST_REVOKED "); serial_write(reason); serial_write("\n");
    KLOG_END();
}
static void done(gu_sandbox *sandbox) {
    worker_line_end(sandbox);
    if((sandbox->tx.value && sandbox->sealed)
#ifdef EIDOLON_NATIVE_BROKER_FS
       || sandbox->file_draft.sealed || sandbox->dir_draft.sealed
#endif
    ) serial_write("EIDOLON_GUEST_DRAFT_READY controller commit or discard\n");
    else { sandbox_discard(sandbox); serial_write("EIDOLON_GUEST_EXIT no sealed draft\n"); }
}
#ifdef EIDOLON_GUEST_LUAU
static void package_slice(gu_sandbox *sandbox,unsigned draft,const pkg_ref *ref,unsigned view,const ei_request *q,
                          size_t length,ei_reply *out) {
    if(length>PK_FILE || !q->n || q->n>EI_DATA) {
        sandbox->package_source.view=0; out->rc=ES_PATH; return;
    }
    if(!q->offset) {
        size_t got=0;
        uint64_t total=0;
        sandbox->package_source.view=0;
        out->rc=pkg_read_ref(&fs,draft,ref,length?q->path:0,0,sandbox->package_source.data,
                            sizeof(sandbox->package_source.data),&got,&total);
        if(out->rc) return;
        if(total!=got) { out->rc=ES_FORMAT; return; }
        bytes(sandbox->package_source.leaf,q->path,length+1);
        sandbox->package_source.size=got;
        sandbox->package_source.next=0;
        sandbox->package_source.view=view;
        if(package_verified!=UINT64_MAX) ++package_verified;
    } else if(sandbox->package_source.view!=view || sandbox->package_source.next!=q->offset ||
              !equals(sandbox->package_source.leaf,q->path)) {
        sandbox->package_source.view=0; out->rc=ES_STALE; return;
    } else if(package_continued!=UINT64_MAX) ++package_continued;
    const size_t left=sandbox->package_source.size-sandbox->package_source.next;
    const size_t n=left<q->n?left:q->n;
    bytes(out->bytes,sandbox->package_source.data+sandbox->package_source.next,n);
    out->rc=ES_OK; out->n=(unsigned)n; out->value=sandbox->package_source.size;
    sandbox->package_source.next+=n;
    if(n==left) sandbox->package_source.view=0;
}
#endif
#ifdef EIDOLON_NATIVE_BROKER
#if EIDOLON_NATIVE_BROKER_TEST
static unsigned broker_cut;
#ifdef EIDOLON_NATIVE_BROKER_FS
static unsigned fs_cut, fs_commit_cut, fs_package_cut;
static unsigned fs_cap_cut;
#endif
#endif
static void native_journal(const ei_request *q,ei_reply *r) {
    _Static_assert((int)EI_JOURNAL_DATA==(int)B_DATA && (int)EI_PATH==(int)B_PATH,"journal bounds");
    _Static_assert((int)EJ_OK==(int)B_OK && (int)EJ_ABSENT==(int)B_ABSENT &&
        (int)EJ_STALE==(int)B_STALE && (int)EJ_CONFLICT==(int)B_CONFLICT &&
        (int)EJ_RETRY==(int)B_RETRY && (int)EJ_REFUSED==(int)B_REFUSED &&
        (int)EJ_STORAGE==(int)B_STORAGE && (int)EJ_LIMIT==(int)B_LIMIT &&
        (int)EJ_RESYNC==(int)B_RESYNC,"journal status ABI");
#ifdef EIDOLON_NATIVE_BROKER_FS
    r->rc=EJ_REFUSED; return;
#endif
    if(q->op==EI_JOURNAL_AVAILABLE) { r->value=1; return; }
    b_message req;
    clear(&req,sizeof(req));
    switch(q->op) {
    case EI_JOURNAL_FRESH: req.op=B_FRESH; break;
    case EI_JOURNAL_SCOPE: req.op=B_SCOPE; break;
    case EI_JOURNAL_RESUME:
        if(q->n>B_SCOPE_TEXT) { r->rc=EJ_REFUSED; return; }
        req.op=B_RESUME; req.n=q->n; bytes(req.data,q->bytes,q->n); break;
    case EI_JOURNAL_OPEN: req.op=B_OPEN; bytes(req.path,q->path,sizeof(req.path)); break;
    case EI_JOURNAL_READ: req.op=B_READ; req.handle=q->offset&UINT16_MAX; req.delta=q->offset>>16; break;
    case EI_JOURNAL_APPEND:
        r->rc=EJ_REFUSED;
        if(q->offset==0 || q->offset>UINT16_MAX || !q->n || q->n>B_DATA) return;
        req.op=B_ADD; req.id=q->offset; req.n=q->n;
        /* The handle is serialized explicitly, independent of alignment. */
        req.handle=(unsigned char)q->path[0]|((unsigned)(unsigned char)q->path[1]<<8);
        bytes(req.data,q->bytes,q->n);
#if EIDOLON_NATIVE_BROKER_TEST
        req.fault=broker_cut; broker_cut=0;
#endif
        break;
    case EI_JOURNAL_QUERY: req.op=B_QUERY; req.id=q->offset; break;
    case EI_JOURNAL_CLOSE: req.op=B_CLOSE; req.handle=q->offset; break;
    default: r->rc=EJ_REFUSED; return;
    }
    b_service_request(0,&req);
    r->rc=(int)req.rc; r->value=req.value;
    if(req.rc==B_OK && req.n<=B_DATA &&
       (req.op==B_READ || req.op==B_FRESH || req.op==B_SCOPE || req.op==B_RESUME)) {
        r->n=(unsigned)req.n;
        bytes(r->bytes,req.data,r->n);
    }
}
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
static int cap_request(unsigned op) {
    return (op>=EI_CAP_GRANTED && op<=EI_CAP_SEAL) || (op>=EI_DIR_READ && op<=EI_DIR_SEAL);
}
/* Resolve the private name backwards through the bounded edit log. A
 * rename moves a name, not the underlying bytes. Only create/replace records
 * own payloads, and unchanged bytes are read directly from the snapshot. */
static efs_rc workspace_lookup(gu_sandbox *sandbox,const char *name,char path[EFS_PATH],
                               const dir_edit **payload,efs_info *info) {
    *payload=0;
    for(unsigned i=sandbox->dir_draft.count;i;i--) {
        const dir_edit *e=&sandbox->dir_draft.edit[i-1];
        if(e->op==EI_DIR_RENAME) {
            if(equals(name,(const char *)e->data)) name=e->name;
            else if(equals(name,e->name)) return EFS_MISSING;
        } else if(equals(name,e->name)) {
            *payload=e;
            *info=(efs_info){.size=e->n,.kind=EFS_FILE};
            return EFS_OK;
        }
    }
    if(!dir_child(sandbox->file_grant.anchor,name,dir_name_length(name),path)) return EFS_PATH_ERROR;
    return efs_snapshot_stat(&fs,sandbox->workspace_snapshot,path,info);
}
static efs_rc workspace_edit(gu_sandbox *sandbox,const ei_request *q,const char *child) {
    const dir_edit *payload;
    efs_info info;
    char path[EFS_PATH],dest[EI_PATH];
    efs_rc rc=workspace_lookup(sandbox,q->path,path,&payload,&info);
    if(q->op==EI_DIR_CREATE) {
        if(rc!=EFS_MISSING) return rc?rc:EFS_EXISTS;
    } else {
        if(rc) return rc;
        if(info.kind!=EFS_FILE) return EFS_KIND;
        if(q->op==EI_DIR_REPLACE) return EFS_OK;
        bytes(dest,q->bytes,q->n); dest[q->n]=0;
        if(equals(q->path,dest)) return EFS_OK;
        rc=workspace_lookup(sandbox,dest,path,&payload,&info);
        if(rc!=EFS_MISSING) return rc?rc:EFS_EXISTS;
    }
    /* The log never mutates directories. An immutable directory at the
       destination's parent is therefore also a directory in the overlay. */
    size_t n=dir_name_length(child);
    while(n && child[n-1]!='/') --n;
    if(n<=1) return EFS_PATH_ERROR;
    bytes(path,child,n-1); path[n-1]=0;
    rc=efs_snapshot_stat(&fs,sandbox->workspace_snapshot,path,&info);
    return rc?rc:info.kind!=EFS_DIR?EFS_KIND:EFS_OK;
}
static void workspace_read(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    const dir_edit *payload;
    efs_info info;
    char path[EFS_PATH];
    a->rc=workspace_lookup(sandbox,q->path,path,&payload,&info);
    if(a->rc) return;
    if(info.kind!=EFS_FILE) { a->rc=ES_KIND; return; }
    size_t got=0;
    if(!payload) a->rc=efs_snapshot_read(&fs,sandbox->workspace_snapshot,path,q->offset,a->bytes,q->n,&got);
    else if(q->offset<payload->n) {
        got=payload->n-q->offset;
        if(got>q->n) got=q->n;
        bytes(a->bytes,payload->data+(size_t)q->offset,got);
    }
    if(!a->rc) a->n=(unsigned)got;
}
static void dispatch_directory(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    if(q->op<EI_DIR_READ || q->op>EI_DIR_SEAL) return;
    a->rc=efs_directory_current(&fs,sandbox->file_grant.anchor,&sandbox->file_grant.target);
    if(a->rc) return;
    if(sandbox->workspace_snapshot) {
        efs_info anchor;
        a->rc=efs_snapshot_stat(&fs,sandbox->workspace_snapshot,sandbox->file_grant.anchor,&anchor);
        if(a->rc) return;
    }
    a->rc=ES_DENIED;
    if(q->op==EI_DIR_SEAL) {
        if(!sandbox->dir_draft.count || sandbox->dir_draft.sealed) return;
        sandbox->dir_draft.sealed=1; a->rc=ES_OK; return;
    }
    char child[EFS_PATH];
    const size_t len=dir_name_length(q->path);
    if(!dir_child(sandbox->file_grant.anchor,q->path,len,child)) { a->rc=ES_PATH; return; }
    if(q->op==EI_DIR_READ) {
        if(sandbox->workspace_snapshot) { workspace_read(sandbox,q,a); return; }
        size_t got=0;
        a->rc=efs_single_file(&fs,0,child);
        if(!a->rc) a->rc=efs_read(&fs,0,child,q->offset,a->bytes,q->n,&got);
        if(!a->rc) a->n=(unsigned)got;
        return;
    }
    if(sandbox->dir_draft.sealed) return;
    if(q->op==EI_DIR_RENAME && (q->n>=EI_PATH ||
       !dir_child(sandbox->file_grant.anchor,(const char *)q->bytes,q->n,child))) {
        a->rc=ES_PATH; return;
    }
    if(sandbox->dir_draft.count==DIR_DRAFT_OPS) { a->rc=ES_LIMIT; return; }
    if(sandbox->workspace_snapshot) {
        a->rc=workspace_edit(sandbox,q,child);
        if(a->rc) return;
    }
    if(!sandbox->dir_draft.count) {
        sandbox->dir_draft.target=sandbox->file_grant.target;
        bytes(sandbox->dir_draft.anchor,sandbox->file_grant.anchor,dir_name_length(sandbox->file_grant.anchor)+1);
        nf_dir_seed(sandbox->dir_draft.digest,&sandbox->dir_draft.target,sandbox->dir_draft.anchor,sandbox->workspace_snapshot!=0);
    }
    dir_edit *e=&sandbox->dir_draft.edit[sandbox->dir_draft.count++];
    e->op=q->op; e->n=q->n;
    bytes(e->name,q->path,len+1); bytes(e->data,q->bytes,q->n);
    nf_dir_digest(sandbox->dir_draft.digest,e->op,e->name,e->data,e->n);
    a->rc=ES_OK;
}
static void dispatch_file_grant(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    a->rc=ES_DENIED;
    if(!sandbox->file_grant.session || sandbox->file_grant.session!=sandbox->owner || q->n>EI_DATA) return;
    if(q->op==EI_CAP_GRANTED) {
        a->rc=ES_OK; a->value=sandbox->file_grant.session; return;
    }
    if(q->capability!=sandbox->file_grant.session) return;
    if(q->op==EI_CAP_CLOSE) {
        sandbox->file_grant.session=0;
        workspace_close(sandbox);
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        clear(&sandbox->dir_draft,sizeof(sandbox->dir_draft));
        a->rc=ES_OK;
    } else if(sandbox->file_grant.directory) {
        dispatch_directory(sandbox,q,a);
    } else if(q->op==EI_CAP_STAT) {
        efs_info info;
        a->rc=efs_target_stat(&fs,&sandbox->file_grant.target,&info);
        if(!a->rc) {
            a->kind=info.kind; a->value=info.size;
            /* Same encoding as the path stat reply on a timed volume. */
            if(info.timed) {
                for(unsigned i=0;i<8;i++) {
                    a->bytes[i]=(uint8_t)(info.created>>(8*i));
                    a->bytes[8+i]=(uint8_t)(info.modified>>(8*i));
                }
                a->n=16;
            }
        }
    } else if(q->op==EI_CAP_READ) {
        size_t got=0;
        a->rc=efs_target_read(&fs,&sandbox->file_grant.target,q->offset,a->bytes,q->n,&got);
        if(!a->rc) a->n=(unsigned)got;
    } else if(sandbox->file_grant.writable && !sandbox->file_draft.sealed) {
        if(q->op==EI_CAP_SEAL && sandbox->file_draft.op) {
            if(!efs_lineage_current(&fs,sandbox->file_draft.target.lineage)) { a->rc=ES_STALE; return; }
            nf_target_digest(sandbox->file_draft.digest,&sandbox->file_draft.target,sandbox->file_draft.op,
                             sandbox->file_draft.offset,sandbox->file_draft.data,sandbox->file_draft.n);
            sandbox->file_draft.sealed=1; a->rc=ES_OK;
        } else if((q->op==EI_CAP_WRITE || q->op==EI_CAP_WRITE_AT) && !sandbox->file_draft.op) {
            const uint64_t limit=(uint64_t)UINT32_MAX*4096;
            if(q->op==EI_CAP_WRITE_AT && (!q->n || q->offset>=limit || q->n>limit-q->offset)) {
                a->rc=ES_LIMIT; return;
            }
            efs_info info;
            a->rc=efs_target_stat(&fs,&sandbox->file_grant.target,&info);
            if(a->rc) return;
            if(!nf_target_writable(&fs,&sandbox->file_grant.target)) { a->rc=ES_DENIED; return; }
            sandbox->file_draft.target=sandbox->file_grant.target;
            a->rc=efs_lineage(&fs,sandbox->file_draft.target.lineage,0);
            if(a->rc) return;
            sandbox->file_draft.offset=q->op==EI_CAP_WRITE_AT?q->offset:0;
            bytes(sandbox->file_draft.data,q->bytes,q->n);
            sandbox->file_draft.n=q->n; sandbox->file_draft.op=q->op;
        }
    }
}
#endif
static void controller_commit(void);
static int worker_draft_pending(gu_sandbox *sandbox) {
    return sandbox->tx.value
#ifdef EIDOLON_NATIVE_BROKER_FS
        || sandbox->file_draft.sealed || sandbox->dir_draft.sealed
#endif
        ;
}
#ifdef EIDOLON_GUEST_NATIVE
/* GU_PUBLISH: the worker asks; the person at the console decides. The worker
   is stopped while the resident owns the console, so it cannot type the
   answer, and input typed before the question is dropped rather than taken
   as one. Approval runs exactly the controller's `commit`, then gives the
   same worker a fresh storage session so the shell carries on. */
static int shell_publish(gu_sandbox *sandbox,const gu_health *health,int *answered) {
    *answered=0;
    worker_line_end(sandbox);
    if(health) return 0;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) { launch_denied(sandbox,"publish","controller"); return 0; }
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(sandbox->file_grant.restricted) {
        serial_write("EIDOLON_PUBLISH_REFUSED capability sessions publish from the controller\n");
        return 0;
    }
#endif
    if(!sandbox->tx.value || !sandbox->sealed) {
        serial_write("EIDOLON_PUBLISH_REFUSED no sealed draft\n");
        return 0;
    }
    /* The answer comes from the line editor even if the program captured
       raw keys; the capture is given back if the draft is kept. */
    const int captured=sandbox->key_captured!=0;
    if(captured) (void)sandbox_capture(sandbox,0);
    while(input_byte()>=0) {}
    serial_write("EIDOLON_PUBLISH_REQUEST the worker asks to publish its sealed draft\n");
    char answer[8];
    const unsigned n=line(answer,sizeof(answer),console_echo,0,"publish? [y/N] ");
    *answered=1;
    const int approved=n<sizeof(answer) && (equals(answer,"y") || equals(answer,"yes"));
    if(!approved) {
        if(captured) (void)sandbox_capture(sandbox,1);
        serial_write("EIDOLON_PUBLISH_DECLINED draft kept\n");
        return 0;
    }
    const uint64_t before=efs_generation(&fs);
    controller_commit();
    const int published=efs_generation(&fs)>before;
    /* A publication or a refused draft ended the session (sandbox_discard()); the
       shell keeps running with a new one. A draft kept after a failure keeps
       its session. */
    if(!sandbox->tx.value && es_grant(&svc,sandbox->owner,"/work",0))
        serial_write("EIDOLON_PUBLISH_SESSION unavailable\n");
    else if(sandbox->tx.value && captured) (void)sandbox_capture(sandbox,1);
    return published;
}
#endif
enum { WORKER_EXIT, WORKER_HEALTHY, WORKER_RESUME, WORKER_THREAD_EXIT, WORKER_PENDING, WORKER_SUBMITTED };
#ifdef EIDOLON_GUEST_LUAU
enum { WORKER_TICKS=90000000, WORKER_CALLS=16384 };
#else
enum { WORKER_TICKS=8000000, WORKER_CALLS=EI_MAX_REQUESTS };
#endif
static int worker_begin(gu_sandbox *sandbox,gu_thread *thread,const gu_health *health) {
    struct frame *regs=&thread->regs;
    if(worker_draft_pending(sandbox)) { serial_write("commit or discard the sealed draft first\n"); return 0; }
    if(!health) {
        if(storage_session_serial==UINT64_MAX) { serial_write("worker unavailable\n"); return 0; }
        sandbox->owner=++storage_session_serial;
#ifdef EIDOLON_NATIVE_BROKER_FS
        if(sandbox->file_grant.restricted) sandbox->file_grant.session=sandbox->owner;
        else
#endif
        if(launch_storage_session(sandbox) && es_grant(&svc,sandbox->owner,"/work",0)) {
            serial_write("worker unavailable\n"); return 0;
        }
    }
#ifndef EIDOLON_RT_DEMAND
    clear(mail,sizeof(mail));
    clear(user_stack,sizeof(user_stack));
#endif
    clear(thread,sizeof(*thread));
    thread->fx[0]=0x7f; thread->fx[1]=3;
    thread->fx[24]=0x80; thread->fx[25]=0x1f;
#ifdef EIDOLON_RT_DEMAND
    thread->mail_snapshot=&sandbox->mail_snapshot;
#endif
    sandbox->thread_cursor=0;
#ifdef EIDOLON_GUEST_LUAU
    _Static_assert(sizeof(health->package)==PK_LABEL+1,"health package name");
    sandbox->health_init=sandbox->health_reads=sandbox->nview=sandbox->invalid_views=0;
    sandbox->package_source.view=0;
    gu_image_start image;
    const int prepared=resident_prepare(sandbox,&image);
    if(prepared!=GU_PREPARE_OK) {
        fault(sandbox,prepared==GU_PREPARE_MEMORY?"out-of-memory":
              prepared==GU_PREPARE_IO?"storage-error":"runtime-image");
        return 0;
    }
#ifdef EIDOLON_GUEST_NATIVE
    regs->rip=image.entry;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) {
        const uint64_t record=resident_startup(sandbox,&image);
        if(!record) { fault(sandbox,"runtime-image"); return 0; }
        regs->rsp=record;
        regs->rdi=record;
    } else
#endif
    regs->rsp=image.stack_top-8; /* SysV x86-64 C entry alignment; no argv / auxv. */
#else
    thread->handling=GU_EVENT_STARTUP;
    thread->image_entry=image.entry;
    gu_event *event=(gu_event *)(void *)personality_event;
    clear(personality_event,sizeof(personality_event));
    clear(personality_stack,sizeof(personality_stack));
    event->kind=GU_EVENT_STARTUP;
    bytes(&event->image,&image,sizeof(image));
    regs->rip=GU_PERSONALITY_CODE;
    regs->rsp=GU_PERSONALITY_STACK+GU_PERSONALITY_STACK_BYTES-8;
#endif
#else
    regs->rip=GU_CODE; regs->rsp=GU_STACK_END-8;
#endif
    regs->cs=0x23; regs->ss=0x1b; regs->flags=0x202;
    sandbox->output_budget=GU_CONSOLE_BYTES;
#ifdef EIDOLON_GUEST_NATIVE
    sandbox->map_budget=GU_NATIVE_MAP_BUDGET; /* the embedded runtime's per-input work */
#endif
    sandbox->cpu_ticks=WORKER_TICKS;
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.managed)
        sandbox->cpu_ticks=(unsigned)(sandbox->launch.time_ms*UINT64_C(1000000)/CP_TICK_NS);
#endif
    sandbox->call_count=0;
    return 1;
}
#ifdef EIDOLON_LAUNCH_RESIDENT
enum { PROCESS_CHILDREN=16, PROCESS_TREE_CHILDREN=8, DETACHED_ROOTS=8, PROCESS_QUANTUM=125000 };
_Static_assert(sizeof(gu_spawn_request)<=EI_DATA && sizeof(gu_child_status)<=EI_DATA,"process mailbox");
static void process_request(gu_sandbox *,gu_thread *,uint64_t,gu_mail *);
static int process_has_peers(const gu_sandbox *);
static uint64_t process_thread_start(gu_sandbox *,const struct frame *);
static int process_schedule(gu_sandbox *,gu_thread *);
#endif
#ifdef EIDOLON_AP_EXEC
enum { AP_TIMER_UNAVAILABLE=1, AP_TIMER_BUDGET };
typedef struct {
    gu_cpu_context cpu;
    gu_sandbox *owner;
    gu_thread *thread;
    uint64_t cr3, submitted, reserved_ns;
    worker_slice result;
    unsigned initialized, executing, stop, slot, last_pool, recalling, offline, stall_test, fast_allowance;
    cp_timer timer;
    uint64_t incarnation, last_incarnation;
    cp_slice pool_slice;
    gu_sandbox *quota_account;
} ap_slice;
static ap_slice ap_slices[EIDOLON_APIC_LIMIT];
static cp_table core_pools;
static cp_timer bsp_worker_timer;
static unsigned stall_test_slot;
static uint64_t background_halts;
#define AP_LEASE_TIMEOUT_NS UINT64_C(250000000)
static unsigned pool_runnable_mask(void);
static unsigned pool_affinity(const gu_sandbox *,int *);
static gu_sandbox *pool_quota_owner(gu_sandbox *);
static unsigned pool_quota_capacity(gu_sandbox *,unsigned,uint64_t);
static int pool_has_quota_carve(unsigned,const gu_sandbox *);
static int pool_other_holder(unsigned,const gu_sandbox *);
static unsigned worker_pool(const gu_sandbox *s) {
    const gu_sandbox *root=s->launch.root;
    return root?root->launch.pool:0;
}
static void worker_timer_check(cp_timer *timer,const unsigned *stop) {
    if(!boot_clock.calibrated) return;
    cp_timer_sample samples[CP_TIMER_SAMPLES];
    apic[0x320/4]=0x10040;
    for(unsigned n=0;n<CP_TIMER_SAMPLES;n++) {
        if(stop && __atomic_load_n(stop,__ATOMIC_ACQUIRE)) break;
        apic[0x380/4]=UINT32_MAX;
        const uint64_t start=clk_monotonic_ns(&boot_clock);
        const unsigned initial=apic[0x390/4];
        for(unsigned spin=0;spin<500000;spin++) {
            if(clk_monotonic_ns(&boot_clock)-start>=UINT64_C(1000000)) break;
            __asm__ volatile("pause");
        }
        const unsigned current=apic[0x390/4];
        const uint64_t elapsed=clk_monotonic_ns(&boot_clock)-start;
        apic[0x380/4]=0;
        samples[n]=(cp_timer_sample){elapsed,current && current<initial?initial-current:0};
        if(n && cp_timer_calibrate(timer,samples,n+1)) break;
    }
}
static void worker_ap_bill(ap_slice *job) {
    if(!job->pool_slice.id) return;
    const unsigned used=job->result.programmed-job->result.remaining;
    cp_return(&core_pools,&job->pool_slice,used,clk_monotonic_ns(&boot_clock));
    if(job->quota_account && job->quota_account->launch.quota_epoch==job->pool_slice.epoch) {
        launch_state *account=&job->quota_account->launch;
        if(account->quota_used<job->pool_slice.ticks) eidolon_park();
        account->quota_used-=job->pool_slice.ticks-used;
    }
    job->quota_account=0;
    gu_sandbox *s=job->owner;
    gu_sandbox *root=s->launch.root;
    s->launch.ap_ticks+=used;
    if(s->launch.weight)
        s->launch.virtual_time+=job->result.elapsed_ns*1024u/s->launch.weight+1;
    if(root && root->launch.weight)
        root->launch.tree_virtual_time+=job->result.elapsed_ns*1024u/root->launch.weight+1;
    job->pool_slice=(cp_slice){0};
}

static void worker_ap_enter(void *arg) {
    ap_slice *job=arg;
    if(!job->initialized) {
        const struct table desc={sizeof(idt)-1,(uintptr_t)idt};
        __asm__ volatile("lidt %0"::"m"(desc):"memory");
        set_msr(0xc0000101,(uintptr_t)&job->cpu);
        set_msr(0xc0000102,0);
        apic[0x3e0/4]=3;
        job->initialized=1;
    }
    if(!job->timer.scale) worker_timer_check(&job->timer,&job->stop);
    if(job->last_pool!=job->pool_slice.id || job->incarnation!=job->last_incarnation) {
        if(features(0,0,0)>=7 && (features(7,0,3)&(1u<<26))) set_msr(0x49,1);
        job->last_pool=job->pool_slice.id;
        job->last_incarnation=job->incarnation;
    }
    if(__atomic_load_n(&job->stop,__ATOMIC_ACQUIRE) || !job->timer.scale) {
        job->result.remaining=job->result.programmed;
        if(!job->timer.scale && !__atomic_load_n(&job->stop,__ATOMIC_ACQUIRE))
            job->result.refused=AP_TIMER_UNAVAILABLE;
        return;
    }
    unsigned programmed=job->result.programmed;
    const int guaranteed=job->pool_slice.quota && !job->pool_slice.borrowed;
    if(guaranteed) {
        const uint64_t now=clk_monotonic_ns(&boot_clock);
        const uint64_t before_boundary=CP_PERIOD_NS-now%CP_PERIOD_NS;
        const unsigned guard_ns=2000;
        if(now/CP_PERIOD_NS!=job->pool_slice.epoch || before_boundary<1000u*CP_TICK_NS+guard_ns) {
            job->result.remaining=programmed;
            return;
        }
        const unsigned avail=(unsigned)((before_boundary-guard_ns)/CP_TICK_NS);
        if(programmed>avail) programmed=avail;
    }
    const unsigned reload=cp_timer_load(job->timer,programmed);
    if(!reload) {
        job->result.remaining=job->result.programmed;
        job->result.refused=AP_TIMER_BUDGET;
        return;
    }
    const uint64_t started=clk_monotonic_ns(&boot_clock);
    apic[0x320/4]=64;
    apic[0x380/4]=reload;
    if(guaranteed) {
        const unsigned armed=apic[0x390/4];
        const uint64_t now=clk_monotonic_ns(&boot_clock);
        const unsigned avail=(unsigned)((CP_PERIOD_NS-now%CP_PERIOD_NS)/CP_TICK_NS);
        if(now/CP_PERIOD_NS!=job->pool_slice.epoch || !armed ||
           armed>cp_timer_load(job->timer,avail)) {
            apic[0x380/4]=0;
            job->result.remaining=job->result.programmed;
            return;
        }
    }
    if(__atomic_fetch_add(&job->owner->launch.running_cpus,1u,__ATOMIC_ACQ_REL))
        __atomic_store_n(&job->owner->launch.parallel,1u,__ATOMIC_RELEASE);
    __atomic_store_n(&job->executing,1u,__ATOMIC_RELEASE);
    gu_resume(job->thread,job->cr3);
    job->result.entered=1;
    __atomic_store_n(&job->executing,0u,__ATOMIC_RELEASE);
    __atomic_fetch_sub(&job->owner->launch.running_cpus,1u,__ATOMIC_ACQ_REL);
    const unsigned remaining=apic[0x390/4];
    apic[0x380/4]=0;
    const unsigned counts=remaining<=reload?reload-remaining:reload;
    job->result.remaining=job->result.programmed-cp_timer_charge(job->timer,counts,programmed);
    if(job->thread->regs.vec==64 || job->thread->regs.vec==IRQ_AP_PREEMPT) apic[0xb0/4]=0;
    if(job->thread->regs.vec==14)
        __asm__ volatile("mov %%cr2,%0":"=r"(job->result.address));
    job->result.elapsed_ns=clk_monotonic_ns(&boot_clock)-started;
}
static ap_slice *worker_ap_thread(const gu_sandbox *sandbox,const gu_thread *thread) {
    const unsigned count=ap_resident_count();
    for(unsigned i=0;i<count;i++)
        if(!ap_slices[i].offline && ap_slices[i].owner==sandbox &&
           (!thread || ap_slices[i].thread==thread)) return &ap_slices[i];
    return 0;
}
static void worker_ap_offline(ap_slice *job) {
    if(job->offline) return;
    gu_sandbox *s=job->owner;
    job->offline=1;
    const unsigned bit=1u<<job->slot;
    core_pools.usable&=~bit;
    core_pools.shared&=~bit;
    for(unsigned i=1;i<CP_POOLS;i++) core_pools.pools[i].mask&=~bit;
    __atomic_store_n(&job->stop,1u,__ATOMIC_RELEASE);
    s->launch.stranded=1;
    s->launch.reason="core-offline";
    for(gu_sandbox *p=s;p;p=p->launch.parent) p->launch.retain_frames=1;
    /* This AP may still read its job, register image and address space.
       None of those objects or their backing/account records may be reused. */
    serial_write("EIDOLON_AP_OFFLINE slot=");
    serial_hex_width(job->slot,2);
    serial_write(" backing-retained\n");
}
static int worker_ap_take(ap_slice *job) {
    if(job->offline) return -1;
    if(ap_resident_take(job->slot-1)) return 1;
    if(clk_monotonic_ns(&boot_clock)-job->submitted<AP_LEASE_TIMEOUT_NS) return 0;
    worker_ap_offline(job);
    return -1;
}
static int worker_ap_local(ap_slice *job) {
    gu_thread *t=job->thread;
    struct frame *f=&t->regs;
    gu_sandbox *s=job->owner;
    if(f->vec!=128) return 0;
    if(f->rax==GU_VM_QUERY && f->rsi<=PAGE) {
        f->rax=f->rdx<=3 && gu_rt_span(&s->address_space,f->rdi,f->rsi,(unsigned)f->rdx);
        return 1;
    }
    if(f->rax!=GU_CLOCK || !(s->launch.granted&GU_CAP_CLOCK)) return 0;
    gu_time time;
    clear(&time,sizeof(time));
    f->rax=0;
    if(f->rdi==GU_CLOCK_MONOTONIC && boot_clock.calibrated) {
        const uint64_t ns=clk_monotonic_ns(&boot_clock);
        time.seconds=(int64_t)(ns/UINT64_C(1000000000));
        time.nanoseconds=(uint32_t)(ns%UINT64_C(1000000000));
        f->rax=1;
    } else if(f->rdi==GU_CLOCK_WALL) f->rax=clk_wall(&boot_clock,&time.seconds,&time.nanoseconds);
    /* APs own this thread's resident mailbox. Other workers can run, but
       no address-space mappings are changed until the BSP drains us. */
    gu_rt_mail_copy(&s->address_space,t->mail_index,t->mail_snapshot,0);
    bytes(t->mail_snapshot->q.bytes,&time,sizeof(time));
    gu_rt_mail_copy(&s->address_space,t->mail_index,t->mail_snapshot,1);
    return 1;
}
static void worker_ap_call(void *arg) {
    ap_slice *job=arg;
    if(job->stall_test) {
        /* Emulate a core that cannot acknowledge, without using guest code. */
        while(job->stall_test) __asm__ volatile("pause":::"memory");
    }
    const unsigned original=job->result.programmed;
    unsigned remaining=original, local=0, fast_only=0;
    uint64_t elapsed=0;
    do {
        job->result=(worker_slice){.programmed=remaining};
        worker_ap_enter(job);
        remaining=job->result.remaining;
        elapsed+=job->result.elapsed_ns;
        if(!job->result.entered) {
            if(fast_only) job->result.refused=0;
            break;
        }
        fast_only=0;
        if(!remaining || local>=job->fast_allowance ||
           __atomic_load_n(&job->stop,__ATOMIC_ACQUIRE)) break;
        const uint64_t service_start=clk_monotonic_ns(&boot_clock);
        if(!worker_ap_local(job)) break;
        const uint64_t service=clk_monotonic_ns(&boot_clock)-service_start;
        elapsed+=service;
        const uint64_t charged=service/CP_TICK_NS+(service%CP_TICK_NS!=0);
        remaining=charged<remaining?remaining-(unsigned)charged:0;
        ++local;
        fast_only=1;
    } while(remaining && local<job->fast_allowance);
    job->result.programmed=original;
    job->result.remaining=remaining;
    job->result.elapsed_ns=elapsed;
    job->result.fast_calls=local;
    job->result.fast_only=fast_only;
}
static void worker_ap_collect(ap_slice *job) {
    gu_sandbox *s=job->owner;
    gu_thread *t=job->thread;
    worker_slice *r=&job->result;
    if(r->remaining>r->programmed || r->programmed>s->launch.reserved_ticks ||
       r->programmed-r->remaining>s->cpu_ticks || t->ap_ready) eidolon_park();
    if(r->fast_calls>job->fast_allowance || job->fast_allowance>s->launch.reserved_fast)
        eidolon_park();
    s->launch.reserved_fast-=job->fast_allowance;
    s->launch.local_calls+=r->fast_calls;
    s->call_count+=r->fast_calls;
    s->launch.reserved_ticks-=r->programmed;
    s->cpu_ticks-=r->programmed-r->remaining;
    const uint64_t spent=r->elapsed_ns;
    uint64_t *left=&s->launch.cpu_left_ns;
    if(spent<job->reserved_ns) *left+=job->reserved_ns-spent;
    else {
        const uint64_t excess=spent-job->reserved_ns;
        *left=excess<*left?*left-excess:0;
    }
    r->charged=1;
    worker_ap_bill(job);
    if((r->entered && !r->fast_only) || r->refused) {
        t->ap_result=*r;
        t->ap_ready=1;
    } else --s->call_count;
    job->owner=0;
}
static void worker_ap_quiesce(gu_sandbox *sandbox,int discard) {
    const unsigned count=ap_resident_count();
    for(unsigned i=0;i<count;i++) {
        ap_slice *job=&ap_slices[i];
        if(job->owner!=sandbox || job->offline) continue;
        __atomic_store_n(&job->stop,1u,__ATOMIC_RELEASE);
        if(!ap_resident_done(i) && !ap_resident_interrupt(i)) worker_ap_offline(job);
    }
    for(unsigned i=0;i<count;i++) {
        ap_slice *job=&ap_slices[i];
        if(job->owner!=sandbox || job->offline) continue;
        int taken;
        while(!(taken=worker_ap_take(job))) background_idle();
        if(taken<0) continue;
        worker_ap_collect(job);
        if(discard) {
            job->thread->ap_ready=0;
            serial_write("EIDOLON_NATIVE_AP_DRAIN slot=");
            serial_hex_width(job->slot,2); serial_write("\n");
        }
    }
}
#endif

static int worker_hardware_step(gu_sandbox *sandbox,gu_thread *thread,uint64_t cr3,
                                worker_slice *result) {
    *result=(worker_slice){0};
#ifdef EIDOLON_AP_EXEC
    unsigned slot=sandbox->launch.ap_slot;
    const unsigned pool=worker_pool(sandbox);
    if(sandbox->launch.stranded) return WORKER_EXIT;
    ap_slice *done=worker_ap_thread(sandbox,thread);
    if(done) {
        const int taken=worker_ap_take(done);
        if(taken<=0) return taken<0?WORKER_EXIT:WORKER_PENDING;
        worker_ap_collect(done);
    }
    if(thread->ap_ready) {
        /* Do not inspect payloads or edit the shared CR3 until every CPU
           using this sandbox has acknowledged departure to its kernel CR3. */
        worker_ap_quiesce(sandbox,0);
        if(sandbox->launch.stranded) return WORKER_EXIT;
        *result=thread->ap_result;
        thread->ap_ready=0;
        if(result->refused) { fault(sandbox,result->refused==AP_TIMER_BUDGET?"timeout":"ap-timer-unsupported"); return WORKER_EXIT; }
        return WORKER_RESUME;
    }
    if((slot || pool) && sandbox->launch.reserved_ticks &&
       (!sandbox->launch.cpu_left_ns || sandbox->launch.reserved_ticks>=sandbox->cpu_ticks))
        return WORKER_PENDING;
#endif
    result->programmed=sandbox->cpu_ticks;
#ifdef EIDOLON_LAUNCH_RESIDENT
    const int scheduled=sandbox->launch.managed;
    uint64_t cpu_start=0;
    if(scheduled) {
        if(launch_expired(sandbox) || !sandbox->launch.cpu_left_ns) {
#ifdef EIDOLON_AP_EXEC
            worker_ap_quiesce(sandbox,1);
            if(sandbox->launch.stranded) return WORKER_EXIT;
#endif
            fault(sandbox,"timeout"); return WORKER_EXIT;
        }
        if(result->programmed>PROCESS_QUANTUM) result->programmed=PROCESS_QUANTUM;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    cp_slice offer={0};
    gu_sandbox *quota_account=0;
    if(pool || slot) {
        if(sandbox->launch.reserved_ticks>=sandbox->cpu_ticks) return WORKER_PENDING;
        const unsigned available=sandbox->cpu_ticks-sandbox->launch.reserved_ticks;
        if(result->programmed>available) result->programmed=available;
        const uint64_t allotted=sandbox->launch.cpu_left_ns/CP_TICK_NS;
        if(result->programmed>allotted) result->programmed=(unsigned)allotted;
        if(!result->programmed) { fault(sandbox,"timeout"); return WORKER_EXIT; }
    }
    if(pool) {
        unsigned idle=0;
        for(unsigned i=0;i<ap_resident_count();i++) if(!ap_slices[i].owner) idle|=1u<<(i+1);
        const uint64_t now=clk_monotonic_ns(&boot_clock);
        int lendable=1;
        idle&=pool_affinity(sandbox,&lendable);
        const int partitioned=pool_has_quota_carve(pool,sandbox->launch.root);
        if(partitioned) lendable=0;
        if(!cp_offer(&core_pools,pool,idle,pool_runnable_mask(),now,lendable,&offer)) return WORKER_PENDING;
        slot=offer.slot;
        if(result->programmed>offer.ticks) result->programmed=offer.ticks;
        if(offer.quota && !offer.borrowed) {
            quota_account=pool_quota_owner(sandbox);
            launch_state *q=&quota_account->launch;
            if(q->quota_epoch!=offer.epoch) { q->quota_epoch=offer.epoch; q->quota_used=0; }
            if(partitioned) {
                const unsigned cap=pool_quota_capacity(quota_account,pool,offer.epoch);
                if(q->quota_used>=cap || cap-q->quota_used<1000) {
                    cp_return(&core_pools,&offer,0,now);
                    return WORKER_PENDING;
                }
                if(result->programmed>cap-q->quota_used) result->programmed=cap-q->quota_used;
            }
            cp_return(&core_pools,&offer,result->programmed,now);
            offer.ticks=result->programmed;
        }
    } else if(slot) {
        if((core_pools.shared&(1u<<slot)) || cp_owner(&core_pools,slot)) {
            fault(sandbox,"pinned-core-reassigned"); return WORKER_EXIT;
        }
        if(ap_slices[slot-1].offline) { fault(sandbox,"core-offline"); return WORKER_EXIT; }
        if(ap_slices[slot-1].owner) return WORKER_PENDING;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    if(slot && sandbox->call_count<WORKER_CALLS &&
       sandbox->launch.reserved_fast>=WORKER_CALLS-sandbox->call_count) {
        if(offer.id) cp_return(&core_pools,&offer,0,clk_monotonic_ns(&boot_clock));
        return WORKER_PENDING;
    }
#endif
    if(sandbox->call_count++>=WORKER_CALLS) {
#ifdef EIDOLON_AP_EXEC
        if(offer.id) cp_return(&core_pools,&offer,0,clk_monotonic_ns(&boot_clock));
        worker_ap_quiesce(sandbox,1);
        if(sandbox->launch.stranded) return WORKER_EXIT;
#endif
        fault(sandbox,"request-limit"); return WORKER_EXIT;
    }
#ifdef EIDOLON_RT_DEMAND
    if(thread->mail_pending) {
        gu_rt_mail_copy(SPACE_ARGS(sandbox) thread->mail_index,thread->mail_snapshot,1);
        thread->mail_pending=0;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    if(slot) {
        ap_slice *job=&ap_slices[slot-1];
        job->owner=sandbox;
        job->thread=thread;
        job->slot=slot;
        job->pool_slice=offer;
        job->quota_account=quota_account;
        if(quota_account) quota_account->launch.quota_used+=offer.ticks;
        job->incarnation=gu_rt_backing_owner(&sandbox->address_space);
        job->recalling=0;
        job->reserved_ns=(uint64_t)result->programmed*CP_TICK_NS;
        sandbox->launch.cpu_left_ns-=job->reserved_ns;
        sandbox->launch.reserved_ticks+=result->programmed;
        sandbox->launch.cores_used|=1u<<slot;
        if(offer.borrowed) {
            ++sandbox->launch.borrowed_slices;
            if(!(sandbox->launch.borrowed_mask&(1u<<slot))) {
                sandbox->launch.borrowed_mask|=1u<<slot;
                worker_line_end(sandbox);
                serial_write("EIDOLON_POOL_BORROW slot=");
                serial_hex_width(slot,2); serial_write("\n");
            }
        }
        job->cr3=cr3;
        job->submitted=clk_monotonic_ns(&boot_clock);
        job->result=*result;
        __atomic_store_n(&job->stop,0u,__ATOMIC_RELAXED);
        job->fast_allowance=WORKER_CALLS-sandbox->call_count-sandbox->launch.reserved_fast;
        if(job->fast_allowance>8) job->fast_allowance=8;
        sandbox->launch.reserved_fast+=job->fast_allowance;
        job->stall_test=stall_test_slot==slot;
        if(job->stall_test) stall_test_slot=0;
        if(ap_resident_submit(slot-1,worker_ap_call,job)!=1) {
            worker_ap_offline(job);
            return WORKER_EXIT;
        }
        if(!sandbox->launch.ap_reported++) {
            worker_line_end(sandbox);
            serial_write("EIDOLON_NATIVE_AP_EXEC slot="); serial_hex_width(slot,2); serial_write("\n");
        }
        return WORKER_SUBMITTED;
    }
    if(sandbox->launch.child_ap && !sandbox->launch.bsp_overlap) {
        ap_slice *child_job=&ap_slices[sandbox->launch.child_ap-1];
        if(__atomic_load_n(&child_job->executing,__ATOMIC_ACQUIRE)) sandbox->launch.bsp_overlap=1;
    }
#endif
    unsigned reload=result->programmed;
#ifdef EIDOLON_AP_EXEC
    if(scheduled) {
        if(!bsp_worker_timer.scale) worker_timer_check(&bsp_worker_timer,0);
        if(!bsp_worker_timer.scale) { fault(sandbox,"bsp-timer-unsupported"); return WORKER_EXIT; }
        const uint64_t allotted=sandbox->launch.cpu_left_ns/CP_TICK_NS;
        if(result->programmed>allotted) result->programmed=(unsigned)allotted;
        reload=cp_timer_load(bsp_worker_timer,result->programmed);
        if(!reload || launch_expired(sandbox)) { fault(sandbox,"timeout"); return WORKER_EXIT; }
    }
#endif
    apic[0x320/4]=64;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(scheduled) cpu_start=clk_monotonic_ns(&boot_clock);
#endif
    apic[0x380/4]=reload;
    gu_resume(thread,cr3);
    const unsigned remaining=apic[0x390/4];
    apic[0x380/4]=0;
#ifdef EIDOLON_AP_EXEC
    if(scheduled) {
        const unsigned counts=remaining<=reload?reload-remaining:reload;
        result->remaining=result->programmed-cp_timer_charge(bsp_worker_timer,counts,result->programmed);
    } else
#endif
    result->remaining=remaining;
    if(thread->regs.vec==64) apic[0xb0/4]=0;
    if(thread->regs.vec==14) __asm__ volatile("mov %%cr2,%0":"=r"(result->address));
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(scheduled) result->elapsed_ns=clk_monotonic_ns(&boot_clock)-cpu_start;
#endif
    return WORKER_RESUME;
}

static int worker_step(gu_sandbox *sandbox,gu_thread *thread,const gu_health *health) {
    struct frame *regs=&thread->regs;
#ifdef EIDOLON_RT_DEMAND
    gu_mail *m=thread->mail_snapshot;
    const uint64_t worker_cr3=gu_rt_cr3(&sandbox->address_space);
#else
    gu_mail *m=(gu_mail *)(void *)mail;
    const uint64_t worker_cr3=(uintptr_t)pml4;
#endif
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    gu_event *event=(gu_event *)(void *)personality_event;
#endif
    worker_slice result;
    const int entered=worker_hardware_step(sandbox,thread,worker_cr3,&result);
    if(entered!=WORKER_RESUME) return entered;
    if(result.remaining>result.programmed || (!result.charged && result.programmed>sandbox->cpu_ticks))
        eidolon_park();
    thread->slice_ticks=result.remaining;
    if(!result.charged) sandbox->cpu_ticks-=result.programmed-result.remaining;
#ifdef EIDOLON_LAUNCH_RESIDENT
    const int scheduled=sandbox->launch.managed;
    if(scheduled && !result.charged) {
        uint64_t *left=&sandbox->launch.cpu_left_ns;
        *left=result.elapsed_ns<*left?*left-result.elapsed_ns:0;
    }
#endif
    if(regs->vec==64) {
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(scheduled && sandbox->cpu_ticks && sandbox->launch.cpu_left_ns && !launch_expired(sandbox)) {
            --sandbox->call_count;
            return WORKER_RESUME;
        }
#endif
        fault(sandbox,launch_expired(sandbox)?"timeout":"timer"); return 0;
    }
    /* Consume an expired interrupt before allowing another worker. */
    if(
#ifdef EIDOLON_AP_EXEC
       ((sandbox->launch.ap_slot || worker_pool(sandbox))?(regs->vec==255 || regs->vec==IRQ_AP_PREEMPT):
#endif
       gk_irq_exit(regs->vec)
#ifdef EIDOLON_AP_EXEC
       )
#endif
    ) {
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        /* Not a request: do not charge it against the call budget. */
        --sandbox->call_count;
        if(!sandbox->cpu_ticks) sandbox->cpu_ticks=1;
        return WORKER_RESUME;
    }
    if(launch_expired(sandbox)
#ifdef EIDOLON_LAUNCH_RESIDENT
       || (scheduled && !sandbox->launch.cpu_left_ns)
#endif
    ) { fault(sandbox,"timeout"); return 0; }
    if(!sandbox->cpu_ticks) { sandbox->cpu_ticks=1; return WORKER_RESUME; }
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    /* Deliver an admissible user exception without interpreting its
       opcode or deciding what the trapped registers mean. */
    if(regs->vec==6 && !thread->handling && gu_rt_span(SPACE_ARGS(sandbox) regs->rip,1,GU_PERM_EXEC)) {
        bytes(&thread->saved_exception,regs,sizeof(thread->saved_exception));
        bytes(&event->trapped,&thread->saved_exception,sizeof(thread->saved_exception));
        regs->rip=GU_PERSONALITY_CODE;
        regs->rsp=GU_PERSONALITY_STACK+GU_PERSONALITY_STACK_BYTES-8;
        regs->flags=0x202;
        event->kind=thread->handling=GU_EVENT_EXCEPTION;
        return WORKER_RESUME;
    }
    if(thread->handling && regs->vec==128) {
        uint64_t op=regs->rax,a=regs->rdi,b=regs->rsi,c=regs->rdx;
        const uint64_t ip=regs->rip;
        if(ip<=GU_PERSONALITY_CODE || ip>=GU_PERSONALITY_CODE+sizeof(personality_code)) {
            fault(sandbox,"event-context"); return 0;
        }
        if(op==GU_EVENT_LAUNCH && thread->handling==GU_EVENT_STARTUP) {
            if(a<GU_STACK || a>=GU_STACK+GU_RUNTIME_STACK || a%16) {
                fault(sandbox,"event-stack"); return 0;
            }
            clear(regs,sizeof(*regs));
            regs->rip=thread->image_entry; regs->rsp=a;
            regs->cs=0x23; regs->ss=0x1b; regs->flags=0x202;
            thread->handling=0;
            return WORKER_RESUME;
        }
        if(op==GU_EVENT_EXIT) {
            if(a || thread->handling!=GU_EVENT_EXCEPTION) { fault(sandbox,"runtime-error"); return 0; }
            if(health) return sandbox->health_init!=0;
            done(sandbox); return 0;
        }
        if(op==GU_EVENT_DONE && thread->handling==GU_EVENT_EXCEPTION) {
            if(!gu_rt_span(SPACE_ARGS(sandbox) event->next,1,GU_PERM_EXEC)) { fault(sandbox,"event-resume"); return 0; }
            bytes(regs,&thread->saved_exception,sizeof(thread->saved_exception));
            regs->rax=event->value; regs->rip=event->next;
            regs->rcx=event->clobber0; regs->r11=event->clobber1;
            thread->handling=0;
            return WORKER_RESUME;
        }
        if(op==GU_EVENT_REFUSE && thread->handling==GU_EVENT_EXCEPTION) {
            bytes(regs,&thread->saved_exception,sizeof(thread->saved_exception));
            thread->handling=0; /* report the original exception */
        } else if(op==GU_VM_QUERY) {
            regs->rax=c<=3 && gu_rt_span(SPACE_ARGS(sandbox) a,b,(unsigned)c);
            return WORKER_RESUME;
        } else if(op==GU_VM_MAP || op==GU_VM_UNMAP || op==GU_VM_READONLY) {
            regs->rax=gu_rt_pages(SPACE_ARGS(sandbox) (unsigned)op,a,b);
            return WORKER_RESUME;
        } else if(op==GU_VM_TLS) {
            regs->rax=0;
            if(!thread->fs_base && gu_rt_span(SPACE_ARGS(sandbox) a,1,GU_PERM_WRITE)) { thread->fs_base=a; regs->rax=1; }
            return WORKER_RESUME;
        } else if(op!=GU_OUTPUT) {
            fault(sandbox,"event-operation"); return 0;
        }
    }
#endif
    if(regs->vec!=128) {
        const uint64_t address=result.address;
        if(regs->vec==14) {
            const uint64_t guard=
#ifdef EIDOLON_RT_DEMAND
                thread->mail_index?GU_THREAD_BASE+(thread->mail_index-1)*GU_THREAD_STRIDE+
                    (GU_THREAD_STACK_FIRST-1)*PAGE:
#endif
                GU_STACK-PAGE;
            if(address>=guard && address<guard+PAGE) {
                fault(sandbox,"stack-overflow"); return 0;
            }
        }
        worker_line_end(sandbox);
        sandbox_discard(sandbox);
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) sandbox->launch.reason="trap";
#endif
        KLOG_BEGIN(LOG_KERNEL,LOG_ERROR);
        serial_write("EIDOLON_GUEST_REVOKED fault=");
        serial_hex_width(regs->vec,2); serial_write(" error=");
        serial_hex_width(regs->error,4); serial_write(" rip="); serial_hex(regs->rip);
        if(regs->vec==14) { serial_write(" cr2="); serial_hex(address); }
        serial_write("\n");
        KLOG_END();
        return 0;
    }
    uint64_t op=regs->rax;
#ifdef EIDOLON_RT_DEMAND
    if(op==GU_LINE || op==GU_PASTE_LINE || op==GU_HEALTH_INIT || op==GU_CLOCK ||
       op==GU_RANDOM || op==GU_KEY || op==GU_OUTPUT || op==GU_SERVICE
#ifdef EIDOLON_LAUNCH_RESIDENT
       || op==GU_CAP_READ || (op>=GU_SPAWN && op<=GU_CHILD_CLOSE)
       || op==GU_DIR_ENTRY || op==GU_DIR_OPEN || op==GU_CAP_WRITE
#ifdef EIDOLON_MODEL_LINK
       || op==GU_MODEL_COMPLETE
#endif
#ifdef EIDOLON_BUILD_HANDOFF
       || op==GU_HANDOFF_APPEND || op==GU_HANDOFF_SEAL
#endif
#endif
    ) {
        gu_rt_mail_copy(SPACE_ARGS(sandbox) thread->mail_index,m,0);
        thread->mail_pending=1;
    }
#endif
    regs->rax=0;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(op==GU_THREAD_START) {
        if(sandbox->launch.active && (sandbox->launch.granted&GU_CAP_THREADS))
            regs->rax=process_thread_start(sandbox,regs);
        return WORKER_RESUME;
    }
    if(op==GU_THREAD_EXIT) {
        if(thread->mail_index) return WORKER_THREAD_EXIT;
        return WORKER_RESUME;
    }
    if(op>=GU_SPAWN && op<=GU_CHILD_CLOSE) {
        if(sandbox->launch.active && sandbox->launch.managed) process_request(sandbox,thread,op,m);
        return WORKER_RESUME;
    }
#endif
    if(op==GU_LINE
#if defined(EIDOLON_GUEST_LUAU) && defined(EIDOLON_GUEST_NATIVE)
       || op==GU_PASTE_LINE
#endif
    ) {
        if(health) { fault(sandbox,"health-interactive"); return 0; }
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_INPUT)) {
            launch_denied(sandbox,"input","input");
            regs->rax=GU_LINE_REJECTED(GU_LINE_BYTES);
            return WORKER_RESUME;
        }
#ifdef EIDOLON_AP_EXEC
        if(sandbox->launch.detached) {
            thread->input_op=(unsigned)op;
            worker_line_end(sandbox);
            serial_write("EIDOLON_JOB_INPUT line requested\n");
            return WORKER_RESUME;
        }
#endif
        if(scheduled && process_has_peers(sandbox)) {
            regs->rax=GU_LINE_REJECTED(GU_LINE_BYTES);
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        sandbox->package_source.view=0;
#endif
        const int paste=op==GU_PASTE_LINE;
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=sandbox->launch.active?sandbox->launch.deadline_ns:0;
#endif
        regs->rax=line((char *)m->q.bytes,paste?EI_DATA:GU_LINE_BYTES,console_echo,paste,paste?0:line_prompt(regs->rdi));
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=0;
#endif
        sandbox->output_mid_line=0; /* the editor ends the input row itself */
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        sandbox->cpu_ticks=WORKER_TICKS; sandbox->call_count=0; sandbox->output_budget=GU_CONSOLE_BYTES;
#ifdef EIDOLON_GUEST_NATIVE
        /* Fresh per-input work for the embedded runtime. A launch is
           limited by live memory instead, which input cannot reset. */
        sandbox->map_budget=GU_NATIVE_MAP_BUDGET;
#endif
    }
#ifdef EIDOLON_GUEST_LUAU
    else if(op==GU_HEALTH_INIT) {
        if(health) {
            if(sandbox->health_init++) { fault(sandbox,"health-restart"); return 0; }
            bytes(&m->health,health,sizeof(*health));
            regs->rax=1;
        }
    }
    else if(op==GU_BUDGET) regs->rax=sandbox->cpu_ticks;
#ifdef EIDOLON_GUEST_NATIVE
    else if(op==GU_CLOCK) {
        gu_time t={0,0};
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_CLOCK)) {
            launch_denied(sandbox,"clock","clock");
            return WORKER_RESUME;
        }
#endif
        if(health) { /* package health checks stay independent of time */ }
        else if(regs->rdi==GU_CLOCK_MONOTONIC && boot_clock.calibrated) {
            const uint64_t ns=clk_monotonic_ns(&boot_clock);
            t.seconds=(int64_t)(ns/UINT64_C(1000000000));
            t.nanoseconds=(uint32_t)(ns%UINT64_C(1000000000));
            regs->rax=1;
        } else if(regs->rdi==GU_CLOCK_WALL)
            regs->rax=(uint64_t)clk_wall(&boot_clock,&t.seconds,&t.nanoseconds);
        _Static_assert(sizeof(t)<=sizeof(m->q.bytes),"clock reply fits the mailbox");
        bytes(m->q.bytes,&t,sizeof(t));
    } else if(op==GU_RANDOM) {
        const uint64_t n=regs->rdi;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_RANDOM)) {
            launch_denied(sandbox,"random","random");
            return WORKER_RESUME;
        }
#endif
        if(!health && n<=GU_RANDOM_MAX && ent_fill(&boot_entropy,m->q.bytes,(size_t)n)==ENT_OK)
            regs->rax=1;
    } else if(op==GU_PUBLISH) {
        int answered;
        regs->rax=(uint64_t)shell_publish(sandbox,health,&answered);
        /* An answer is input, like a line: renew the per-input budgets.
           A refusal asked nobody, so it renews nothing; otherwise a
           program could loop on refusals to escape every budget. */
        if(answered) {
            sandbox->cpu_ticks=WORKER_TICKS;
            sandbox->call_count=0;
            sandbox->output_budget=GU_CONSOLE_BYTES;
        }
    } else if(op==GU_KEY && !health) {
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_INPUT)) {
            launch_denied(sandbox,"key","input");
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=sandbox->launch.active?sandbox->launch.deadline_ns:0;
#endif
#ifdef EIDOLON_AP_EXEC
        if(sandbox->launch.detached) {
            launch_state *l=&sandbox->launch;
            if(regs->rdi==GU_KEY_LAYOUT) regs->rax=console_layout()==KBD_UK;
            else if(regs->rdi==GU_KEY_CAPTURE) {
                l->virtual_capture=regs->rsi!=0;
                l->queued_key=0;
                regs->rax=1;
            } else if(regs->rdi==GU_KEY_NEXT && l->virtual_capture && regs->rsi<=GU_KEY_WAIT_MAX) {
                if(l->queued_key) {
                    bytes(m->q.bytes,&l->virtual_key,sizeof(l->virtual_key));
                    l->queued_key=0;
                    regs->rax=1;
                } else if(regs->rsi) {
                    const uint64_t now=clk_monotonic_ns(&boot_clock);
                    const uint64_t span=regs->rsi*UINT64_C(1000000);
                    thread->input_until=(now<l->deadline_ns && span<l->deadline_ns-now)?
                        now+span:l->deadline_ns;
                    thread->input_op=GU_KEY;
                }
            }
            sandbox->input_deadline_ns=0;
            return WORKER_RESUME;
        }
#endif
        uint64_t key_arg=regs->rsi;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(scheduled && regs->rdi==GU_KEY_NEXT && process_has_peers(sandbox)) key_arg=0;
#endif
        regs->rax=key_call(sandbox,regs->rdi,key_arg,m->q.bytes);
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=0;
#endif
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
    }
    else if(op==GU_VM_QUERY) {
        uint64_t perm=regs->rdx;
        regs->rax=perm<=3 && gu_rt_span(SPACE_ARGS(sandbox) regs->rdi,regs->rsi,(unsigned)perm);
    } else if(op==GU_VM_MAP || op==GU_VM_MAP_REQUIRED) {
        const uint64_t n=regs->rsi;
        if(op==GU_VM_MAP_REQUIRED && launch_storage_session(sandbox)) return WORKER_RESUME;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) {
            /* A launch's budget limits live anonymous memory: an unmap
               gives its pages back. Past it a map fails and the
               program carries on; only failed admission ends a run. */
            unsigned live=0, peak=0;
            uint32_t touched=0;
            gu_rt_backing_stats(SPACE_ARGS(sandbox) &live,&peak,&touched);
            const uint64_t live_bytes=(uint64_t)(live+gu_rt_thread_frames(&sandbox->address_space))*PAGE;
            const int fits=n<=sandbox->launch.memory_bytes && live_bytes<=sandbox->launch.memory_bytes-n;
            if(!fits) ++sandbox->launch.maps_denied;
            else if(n<=GU_NATIVE_MAP_BATCH && gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_MAP,regs->rdi,n))
                regs->rax=1;
        } else
#endif
        if(n<=GU_NATIVE_MAP_BATCH && n<=sandbox->map_budget && gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_MAP,regs->rdi,n)) {
            sandbox->map_budget-=n;
            regs->rax=1;
        }
        if(op==GU_VM_MAP_REQUIRED && !regs->rax) {
            fault(sandbox,"out-of-memory"); return WORKER_EXIT;
        }
    } else if(op==GU_VM_UNMAP) {
        regs->rax=gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_UNMAP,regs->rdi,regs->rsi);
    }
#endif
#endif
    else if(op==GU_OUTPUT) {
        unsigned n=m->q.n;
        if(n>EI_DATA || n>sandbox->output_budget) { fault(sandbox,"output-limit"); return 0; }
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_CONSOLE)) {
            launch_denied(sandbox,"output","console");
            regs->rax=1; /* GU_OUTPUT reports failure as nonzero */
            return WORKER_RESUME;
        }
#endif
        sandbox->output_budget-=n;
        for(unsigned i=0;i<n;i++) {
            unsigned c=m->q.bytes[i];
            const uint8_t safe=c=='\n'||c=='\t'||(c>=32 && c<127)?(uint8_t)c:(uint8_t)'?';
#ifdef EIDOLON_AP_EXEC
            if(sandbox->launch.detached) {
                launch_state *l=&sandbox->launch;
                if(c!='\n') l->out_line[l->out_line_n++]=safe;
                if((c=='\n' || l->out_line_n==sizeof(l->out_line)) && !worker_output_line(sandbox)) {
                    regs->rax=1; break;
                }
                continue;
            }
#endif
            if(!serial_put_checked(safe)) { regs->rax=1; break; }
            sandbox->output_mid_line=c!='\n';
        }
#ifdef EIDOLON_LAUNCH_RESIDENT
    } else if(op==GU_CAP_READ) {
        regs->rax=launch_read(sandbox,regs->rdi,regs->rsi,regs->rdx,m);
    } else if(op==GU_DIR_ENTRY) {
        regs->rax=launch_dir_entry(sandbox,regs->rdi,regs->rsi,m);
    } else if(op==GU_DIR_OPEN) {
        regs->rax=launch_dir_open(sandbox,regs->rdi,m);
    } else if(op==GU_CAP_CLOSE) {
        regs->rax=launch_close(sandbox,regs->rdi);
    } else if(op==GU_CAP_WRITE) {
        regs->rax=launch_write(sandbox,regs->rdi,regs->rsi,regs->rdx,m);
#ifdef EIDOLON_MODEL_LINK
    } else if(op==GU_MODEL_COMPLETE) {
        if(!health && sandbox->launch.active && !sandbox->launch.managed &&
           (sandbox->launch.granted&GU_CAP_MODEL)) {
            regs->rax=model_complete(&sandbox->launch,m);
            if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        } else launch_denied(sandbox,"model","model");
#endif
#ifdef EIDOLON_BUILD_HANDOFF
    } else if(op==GU_HANDOFF_APPEND || op==GU_HANDOFF_SEAL) {
        if(sandbox->launch.handoff_mode==HANDOFF_BUILD)
            regs->rax=handoff_stage(op,regs->rdi,regs->rsi,regs->rdx,m);
#endif
    } else if(op==GU_SERVICE) {
        clear(&sandbox->reply,sizeof(sandbox->reply));
        if(sandbox->launch.active) {
            launch_denied(sandbox,"service","path");
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#else
    } else if(op==GU_SERVICE) {
        /* The sole worker is stopped and cannot change this mailbox
           during dispatch. No user pointer is dereferenced. */
        clear(&sandbox->reply,sizeof(sandbox->reply));
#endif
#ifdef EIDOLON_NATIVE_BROKER
        if(((m->q.op>=EI_JOURNAL_AVAILABLE && m->q.op<=EI_JOURNAL_CLOSE) ||
            (m->q.op>=EI_JOURNAL_FRESH && m->q.op<=EI_JOURNAL_SCOPE))
#ifdef EIDOLON_NATIVE_BROKER_FS
           && !sandbox->file_grant.restricted
#endif
        ) {
            if(health) sandbox->reply.rc=EJ_REFUSED;
            else native_journal(&m->q,&sandbox->reply);
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#ifndef EIDOLON_NATIVE_BROKER_FS
        /* No resident draft may coexist with broker publication/remount. */
        if(m->q.op==EI_BEGIN || m->q.op==EI_WRITE || m->q.op==EI_WRITE_AT ||
           m->q.op==EI_MKDIR || m->q.op==EI_SEAL || m->q.op==EI_DISCARD) {
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#endif
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        unsigned cut=0;
        const unsigned request=m->q.op;
        if((sandbox->file_grant.restricted!=0) != cap_request(request)) {
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
        const uint64_t before=efs_generation(&fs);
#if EIDOLON_NATIVE_BROKER_TEST
        if(request==EI_WRITE && fs_cut) { cut=fs_cut; fs_cut=0; }
        if(request==EI_CAP_READ && fs_cap_cut) { cut=fs_cap_cut; fs_cap_cut=0; }
        if(request==EI_PACKAGE_READ && fs_package_cut) { cut=fs_package_cut; fs_package_cut=0; }
#endif
        if(!b_service_fs_begin(request,cut)) {
            sandbox->reply.rc=ES_IO;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
        if(before!=efs_generation(&fs)) {
            sandbox->package_source.view=0;
            /* Do not reuse an old ID for a new package in this VM. */
            sandbox->invalid_views=sandbox->nview;
        }
        if((health || sandbox->tx.value) && !fs.editing) {
            if(sandbox->tx.value) { (void)es_abort(&svc,sandbox->owner,sandbox->tx); sandbox->tx.value=0; sandbox->sealed=0; }
            sandbox->reply.rc=ES_STALE;
            (void)b_service_fs_end(request,0);
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        if(m->q.op!=EI_PACKAGE_READ) sandbox->package_source.view=0;
        if(m->q.op==EI_PACKAGE_RESOLVE || m->q.op==EI_PACKAGE_READ) {
            if(health && sandbox->health_reads++>=512) {
#ifdef EIDOLON_NATIVE_BROKER_FS
                (void)b_service_fs_end(request,0);
#endif
                fault(sandbox,"health-read-limit"); return 0;
            }
            unsigned end=0;
            while(end<EI_PATH && m->q.path[end]) ++end;
            sandbox->reply.rc=ES_PATH;
            if(end<EI_PATH && m->q.op==EI_PACKAGE_RESOLVE && m->q.offset<=sandbox->nview &&
               (!m->q.offset || m->q.offset>sandbox->invalid_views)) {
                const pkg_ref *from=m->q.offset?&sandbox->package_views[m->q.offset-1]:0;
                pkg_ref next;
                sandbox->reply.rc=pkg_resolve(&fs,health!=0,from,m->q.path,&next);
                if(!sandbox->reply.rc) {
                    unsigned i=sandbox->invalid_views;
                    while(i<sandbox->nview && (!equals(sandbox->package_views[i].name,next.name) ||
                          !equals(sandbox->package_views[i].version,next.version))) ++i;
                    if(i==sandbox->nview) {
                        if(i==PK_VIEWS) sandbox->reply.rc=ES_LIMIT;
                        else { bytes(&sandbox->package_views[sandbox->nview],&next,sizeof(next)); ++sandbox->nview; }
                    } else {
                        for(unsigned j=0;j<32;j++) if(sandbox->package_views[i].hash[j]!=next.hash[j]) {
                            sandbox->reply.rc=ES_STALE; break;
                        }
                    }
                    if(!sandbox->reply.rc) sandbox->reply.value=i+1;
                }
            } else if(end<EI_PATH && m->q.op==EI_PACKAGE_READ && m->q.n<=EI_DATA) {
                unsigned id=m->q.bytes[0];
                if(id>sandbox->invalid_views && id<=sandbox->nview) package_slice(sandbox,health!=0,&sandbox->package_views[id-1],id,&m->q,end,&sandbox->reply);
            }
            if(sandbox->reply.rc) sandbox->package_source.view=0;
        } else if(m->q.op==EI_PACKAGE) {
            if(health && sandbox->health_reads++>=512) {
#ifdef EIDOLON_NATIVE_BROKER_FS
                (void)b_service_fs_end(request,0);
#endif
                fault(sandbox,"health-read-limit"); return 0;
            }
            unsigned end=0,slash=EI_PATH;
            while(end<EI_PATH && m->q.path[end]) {
                if(m->q.path[end]=='/' && slash==EI_PATH) slash=end;
                ++end;
            }
            char *module=0;
            if(slash<end) { m->q.path[slash]=0; module=m->q.path+slash+1; }
            size_t got=0;
            sandbox->reply.rc=end<EI_PATH && m->q.n<=EI_DATA?
                pkg_read(&fs,health!=0,m->q.path,module,m->q.offset,sandbox->reply.bytes,m->q.n,&got,&sandbox->reply.value):ES_PATH;
            sandbox->reply.n=(unsigned)got;
        } else if(health) sandbox->reply.rc=ES_DENIED;
        else
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
            if(sandbox->file_grant.restricted) dispatch_file_grant(sandbox,&m->q,&sandbox->reply);
            else
#endif
            eid_dispatch(&fs,&svc,sandbox->owner,"/work",&sandbox->tx,&sandbox->sealed,&m->q,&sandbox->reply);
#ifdef EIDOLON_NATIVE_BROKER_FS
        if(!sandbox->reply.rc && request==EI_BEGIN) clear(sandbox->draft_digest,sizeof(sandbox->draft_digest));
        if(sandbox->tx.value && m->q.n<=EI_DATA &&
           (request==EI_WRITE || request==EI_WRITE_AT || request==EI_MKDIR))
            nf_digest(sandbox->draft_digest,&m->q);
        (void)b_service_fs_end(request,cut);
        if(sandbox->tx.value && !fs.editing) {
            (void)es_abort(&svc,sandbox->owner,sandbox->tx); sandbox->tx.value=0; sandbox->sealed=0;
        }
#endif
        bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
    } else if(op==GU_EXIT) {
#ifdef EIDOLON_GUEST_NATIVE
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) {
            if(regs->rdi>255) { fault(sandbox,"exit-status"); return 0; }
            sandbox->launch.status=(unsigned)regs->rdi;
            sandbox->launch.reason=0;
            launch_seal_write(sandbox);
            done(sandbox);
            return 0;
        }
#endif
        if(regs->rdi) { fault(sandbox,"runtime-error"); return 0; }
        if(health) return sandbox->health_init!=0;
        done(sandbox);
#elif defined(EIDOLON_GUEST_LUAU)
        fault(sandbox,"wrong-exit-abi");
#else
        done(sandbox);
#endif
        return 0;
    } else { fault(sandbox,"bad-call"); return 0; }
    return WORKER_RESUME;
}
static void worker_release(gu_sandbox *sandbox,const gu_health *health) {
    (void)sandbox; (void)health;
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.retain_frames) {
        serial_write("EIDOLON_AP_QUARANTINE retained until reboot\n");
        return;
    }
    if(__atomic_load_n(&sandbox->launch.running_cpus,__ATOMIC_ACQUIRE) ||
       sandbox->launch.reserved_ticks || worker_ap_thread(sandbox,0)) eidolon_park();
#endif
#ifdef EIDOLON_NATIVE_BROKER
    if(!health && launch_storage_session(sandbox)) b_service_forget_handles(0);
#endif
#ifdef EIDOLON_RT_DEMAND
    unsigned live,peak,left;
    uint32_t touched;
    uint64_t incarnation=gu_rt_backing_owner(&sandbox->address_space);
    unsigned image_frames=gu_rt_image_frames(&sandbox->address_space), stack_frames=gu_rt_stack_frames(&sandbox->address_space);
    unsigned control_frames=gu_rt_control_frames(&sandbox->address_space);
    clear(&sandbox->mail_snapshot,sizeof(sandbox->mail_snapshot));
    gu_rt_backing_stats(SPACE_ARGS(sandbox) &live,&peak,&touched);
    gu_rt_backing_reclaim(&sandbox->address_space);
    gu_rt_backing_stats(SPACE_ARGS(sandbox) &left,&peak,&touched);
    if(incarnation) {
        serial_write("EIDOLON_BACKING_RELEASE before=");
        serial_hex(live);
        serial_write(" peak="); serial_hex(peak);
        serial_write(" after="); serial_hex(left);
        serial_write(" extents="); serial_hex(touched);
        serial_write(" owner="); serial_hex(incarnation);
        serial_write("\n");
    }
    if(image_frames) {
        serial_write("EIDOLON_IMAGE_FRAMES_RELEASE before=");
        serial_hex(image_frames);
        serial_write(" after=");
        serial_hex(gu_rt_image_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(stack_frames) {
        serial_write("EIDOLON_STACK_FRAMES_RELEASE before=");
        serial_hex(stack_frames);
        serial_write(" after=");
        serial_hex(gu_rt_stack_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(control_frames) {
        serial_write("EIDOLON_CONTROL_FRAMES_RELEASE before=");
        serial_hex(control_frames);
        serial_write(" after=");
        serial_hex(gu_rt_control_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(left || gu_rt_image_frames(&sandbox->address_space) || gu_rt_stack_frames(&sandbox->address_space) || gu_rt_control_frames(&sandbox->address_space) || gu_rt_cr3(&sandbox->address_space)) eidolon_park();
#endif
}
static int worker(const gu_health *health) {
    gu_sandbox *sandbox=&worker_sandbox;
    int result=WORKER_EXIT;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.managed) return process_schedule(sandbox,&worker_thread);
#endif
    if(worker_begin(sandbox,&worker_thread,health))
        do {
#ifdef EIDOLON_AP_EXEC
            (void)background_tick();
#endif
            result=worker_step(sandbox,&worker_thread,health);
        } while(result==WORKER_RESUME);
    worker_release(sandbox,health);
    return result;
}
#ifdef EIDOLON_GUEST_LUAU
static int prefix(const char *s,const char *p) {
    while(*p && *s==*p) { ++s; ++p; }
    return !*p;
}
#if EIDOLON_PKG_TEST
static int package_cut(void *unused) {
    (void)unused;
    serial_write("EIDOLON_PKG_CUT pre-publication\n");
    eidolon_park();
}
#endif
/* These labels identify supported execution profiles, not artifact hashes.
   Keep them distinct even when two profiles share a loader and disk format. */
static const char *package_profile(void) {
#if defined(EIDOLON_GUEST_NATIVE_PACKAGES)
    return "native-v2";
#elif defined(EIDOLON_GUEST_NATIVE)
    return "native-fixture";
#else
    return "compat-v2";
#endif
}
static int package_health(void *arg) {
#if defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_GUEST_NATIVE_PACKAGES)
    (void)arg;
    serial_write("EIDOLON_PKG_HEALTH_UNAVAILABLE native ABI fixture\n");
    return 0;
#else
    serial_write("EIDOLON_PKG_HEALTH_BEGIN unpublished catalog profile=");
    serial_write(package_profile()); serial_write("\n");
    int ok=worker(arg);
    serial_write(ok?"EIDOLON_PKG_HEALTH_PASS profile=":"EIDOLON_PKG_HEALTH_FAIL profile=");
    serial_write(package_profile()); serial_write("\n");
    return ok;
#endif
}
static void package_row(void *ctx,const pkg_report *r) {
    unsigned *rows=ctx;
    ++*rows;
    serial_write(r->type==PK_REPORT_DEPENDENCY?"  pins ":r->type==PK_REPORT_BLOCKER?"  pinned by ":"  ");
    serial_write(r->ref.name); serial_write(" "); serial_write(r->ref.version);
    if(r->type!=PK_REPORT_DEPENDENCY) {
        serial_write(r->active?" active":" retained");
        if(r->type==PK_REPORT_VERSION) {
            serial_write(r->strict?" EIDPKG2":" EIDPKG1");
            serial_write(" entry="); serial_write(r->entry);
        }
    }
    serial_write(" sha256=");
    for(unsigned i=0;i<32;i++) serial_hex_width(r->ref.hash[i],2);
    serial_write("\n");
}
static void package_query(char *cmd,unsigned op) {
    char *version=0;
    if(op!=PK_QUERY_LIST) {
        version=cmd;
        while(*version && *version!=' ') ++version;
        if(!*version) { serial_write("usage: pkg show / why NAME VERSION\n"); return; }
        *version++=0;
    }
    unsigned rows=0;
    serial_write("EIDOLON_PKG_INSPECT committed generation=");
    serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    int rc=pkg_inspect(&fs,op,cmd,version,package_row,&rows);
    if(rc) {
        serial_write("EIDOLON_PKG_INSPECT_REFUSED rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        if(!rows) serial_write("  no installed versions\n");
        else if(op==PK_QUERY_PINS && rows==1) serial_write("  no installed dependents\n");
        serial_write("EIDOLON_PKG_INSPECT_OK\n");
    }
}
#ifdef EIDOLON_PKG_OBJECTS
static void package_retire(char *cmd) {
    char *version=cmd;
    while(*version && *version!=' ') ++version;
    const char *why="usage: remove NAME VERSION";
    pkg_report blocker={0};
    int rc=ES_PATH;
    if(*version) {
        *version++=0;
        if(worker_draft_pending(&worker_sandbox)) { rc=ES_STATE; why="worker-draft-pending"; }
        else rc=pkg_retire(&fs,cmd,version,&why,&blocker);
    }
    if(rc) {
        serial_write("EIDOLON_PKG_REFUSED "); serial_write(why);
        if(blocker.type==PK_REPORT_BLOCKER) {
            serial_write(" by "); serial_write(blocker.ref.name); serial_write(" ");
            serial_write(blocker.ref.version); serial_write(blocker.active?" active":" retained");
        }
        serial_write("\n");
    } else {
        serial_write("EIDOLON_PKG_REMOVED "); serial_write(cmd); serial_write(" ");
        serial_write(version); serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    }
}
#endif
#ifdef EIDOLON_PKG_RECODE
static eo_hold held_object;
static uint8_t object_plain[OC_MAX];
static int object_digit(char c) {
    if(c>='0' && c<='9') return c-'0';
    return c>='a' && c<='f'?c-'a'+10:-1;
}
static void object_command(const char *arg,unsigned op,int cut) {
    uint8_t digest[32];
    unsigned mode=0;
    int rc=EFS_PATH_ERROR;
    const char *event="refused";
    if(worker_draft_pending(&worker_sandbox)) rc=EFS_STATE;
    else if(op==3) {
        mode=held_object.mode;
        rc=eo_hold_finish(&fs,&held_object,object_plain,sizeof(object_plain));
        event="resumed";
    } else if(op==4) {
        rc=eo_hold_drop(&fs,&held_object);
        event="released";
    } else {
        for(unsigned i=0;i<32;i++) {
            int a=object_digit(*arg);
            if(a<0) goto result;
            ++arg;
            int b=object_digit(*arg);
            if(b<0) goto result;
            ++arg;
            digest[i]=(uint8_t)(16*a+b);
        }
        if(op==0) {
            if(*arg++!=' ') goto result;
            char path[EFS_PATH]="/work/recode/";
            size_t i=13;
            for(;*arg;arg++) {
                char c=*arg;
                if(i>=45 || !((c>='a' && c<='z') || (c>='0' && c<='9') || c=='-')) goto result;
                path[i++]=c;
            }
            if(i==13) goto result;
            path[i]=0;
            efs_prepublished hook=0;
#if EIDOLON_PKG_TEST
            if(cut) hook=package_cut;
#else
            (void)cut;
#endif
            rc=eo_recode(&fs,digest,path,object_plain,sizeof(object_plain),hook);
            event="published";
        } else if(!*arg && op==1) {
            rc=eo_hold_open(&fs,digest,&held_object);
            mode=held_object.mode;
            event="held";
        } else if(!*arg && op==2) {
            rc=eo_verify(&fs,digest,object_plain,sizeof(object_plain),&mode);
            event="verified";
        }
    }
result:
    serial_write("EIDOLON_OBJECT ");
    if(rc) {
        serial_write("refused rc="); serial_hex_width((unsigned)rc,2);
    } else {
        serial_write(event);
        if(mode) { serial_write(" codec="); serial_write(eo_mode_name(mode)); }
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
}
#endif
static void package_command(char *cmd,int cut,int activate,int checked) {
    const char *reason="usage: install[-checked] / activate[-checked] NAME VERSION [BOOLEAN_EXPRESSION]";
    char *version=cmd;
    while(*version && *version!=' ') ++version;
    int rc=ES_PATH;
    if(*version) {
        *version++=0;
        char *check=version;
        while(*check && *check!=' ') ++check;
        if(checked && *check) *check++=0;
        if(worker_draft_pending(&worker_sandbox)) { reason="worker-draft-pending"; rc=ES_STATE; }
        else {
            efs_prepublished hook=0;
#if EIDOLON_PKG_TEST
            if(cut) hook=package_cut;
#else
            (void)cut;
#endif
            gu_health health;
            clear(&health,sizeof(health));
            unsigned n=0;
            while(n<PK_LABEL && cmd[n]) ++n;
            bytes(health.package,cmd,n);
            if(checked) {
                n=0;
                while(check[n]) ++n;
                bytes(health.expression,check,n);
            }
            rc=activate?pkg_activate(&fs,cmd,version,checked?package_health:0,hook,&health,&reason):
                        pkg_install(&fs,cmd,version,checked?package_health:0,hook,&health,&reason);
        }
    }
    if(rc) {
        serial_write("EIDOLON_PKG_REFUSED "); serial_write(reason); serial_write(" rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        serial_write(activate?"EIDOLON_PKG_ACTIVATED ":"EIDOLON_PKG_INSTALLED "); serial_write(cmd); serial_write(" ");
        serial_write(version); serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    }
}

static void package_checked_for(char *cmd,int activate) {
    char *rest=cmd;
    while(*rest && *rest!=' ') ++rest;
    if(*rest) *rest++=0;
    if(!equals(cmd,package_profile())) {
        serial_write("EIDOLON_PKG_REFUSED runtime-profile active=");
        serial_write(package_profile()); serial_write("\n");
        return;
    }
    package_command(rest,0,activate,1);
}

#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
typedef struct {
    uint64_t id;
    uint8_t lineage[16];
    unsigned qualified;
} native_request;
static int request_hex(unsigned c) {
    if(c>='0' && c<='9') return (int)(c-'0');
    c|=32u;
    return c>='a' && c<='f'?(int)(c-'a'+10):-1;
}
static int request_parse(const char *s,native_request *req) {
    *req=(native_request){0};
    while(*s>='0' && *s<='9') {
        unsigned digit=(unsigned)(*s++-'0');
        if(req->id>(UINT64_C(9007199254740991)-digit)/10) return 0;
        req->id=req->id*10+digit;
    }
    if(!req->id || (*s && *s!='@')) return 0;
    if(!*s) return 1;
    ++s; req->qualified=1;
    for(unsigned i=0;i<16;i++) {
        int hi=request_hex((unsigned char)*s);
        if(hi<0) return 0;
        ++s;
        int lo=request_hex((unsigned char)*s);
        if(lo<0) return 0;
        ++s;
        req->lineage[i]=(uint8_t)((unsigned)hi*16+(unsigned)lo);
    }
    return !*s;
}
static void native_cap_worker(const char *path,unsigned writable) {
    if(worker_draft_pending(&worker_sandbox)) { serial_write("commit or discard the sealed draft first\n"); return; }
    if(!b_service_fs_ready()) { serial_write("file grant storage unavailable\n"); return; }
    uint8_t lineage[16];
    efs_rc rc=efs_lineage(&fs,lineage,0);
    if(!rc) rc=efs_target_file(&fs,path,&worker_sandbox.file_grant.target);
    if(!rc && writable && (!prefix(path,"/work/") || !fs.dev.write || !fs.dev.flush ||
                           !nf_target_writable(&fs,&worker_sandbox.file_grant.target)))
        rc=EFS_DENIED;
    if(rc) {
        serial_write("file grant refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    worker_sandbox.file_grant.restricted=1; worker_sandbox.file_grant.writable=writable;
    worker(0);
    clear(&worker_sandbox.file_grant,sizeof(worker_sandbox.file_grant));
}
static void native_dir_worker(const char *path,unsigned workspace) {
    if(worker_draft_pending(&worker_sandbox)) { serial_write("commit or discard the sealed draft first\n"); return; }
    if(!b_service_fs_ready()) { serial_write("directory grant storage unavailable\n"); return; }
    uint8_t lineage[16];
    efs_rc rc=efs_lineage(&fs,lineage,0);
    if(!rc && ((!equals(path,"/work") && !prefix(path,"/work/")) ||
               !fs.dev.write || !fs.dev.flush)) rc=EFS_DENIED;
    if(!rc) rc=efs_target_directory(&fs,path,&worker_sandbox.file_grant.target);
    if(!rc && workspace) rc=efs_snapshot_open(&fs,path,&worker_sandbox.workspace_snapshot);
    if(rc) {
        serial_write("directory grant refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    bytes(worker_sandbox.file_grant.anchor,path,dir_name_length(path)+1);
    worker_sandbox.file_grant.restricted=1; worker_sandbox.file_grant.directory=1;
    worker(0);
    /* Also cover setup failures before there was a worker to revoke. */
    if(!worker_sandbox.dir_draft.sealed) workspace_close(&worker_sandbox);
    clear(&worker_sandbox.file_grant,sizeof(worker_sandbox.file_grant));
}
static void serial_utc(int64_t);
static void native_lineage_hex(const uint8_t lineage[16]) {
    for(unsigned i=0;i<16;i++) serial_hex_width(lineage[i],2);
}
static void native_lineage_suffix(const uint8_t lineage[16]) {
    serial_write(" lineage="); native_lineage_hex(lineage); serial_write("\n");
}
static void native_fs_status(const char *s,const native_request *req,uint64_t generation) {
    serial_write(s); serial_write(" id="); serial_hex(req->id);
    serial_write(" generation="); serial_hex_width(generation,4);
    native_lineage_suffix(req->lineage);
}
/* Every operation reply keeps the request's lineage, even if the reply
   comes after a broker replacement or from a surviving older ledger. */
static void native_receipt_status(const char *s,const native_request *req,uint64_t generation,
                                  unsigned rc,uint64_t time) {
    serial_write(s); serial_write(" id="); serial_hex(req->id);
    serial_write(" generation="); serial_hex_width(generation,4);
    serial_write(" state=");
    serial_write(lc_operation_name(nf_receipt_state(rc,efs_lineage_current(&fs,req->lineage))));
    if(rc==NF_RECEIPT_OK) {
        serial_write(" time=");
        if(time) serial_utc((int64_t)(time/UINT64_C(1000000000)));
        else serial_write("unknown");
    }
    native_lineage_suffix(req->lineage);
}
static void native_lineage_command(void) {
    uint8_t lineage[16];
    uint64_t since;
    if(!b_service_fs_ready() || efs_lineage(&fs,lineage,&since)) {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE\n"); return;
    }
    serial_write("EIDOLON_NATIVE_FS_LINEAGE lineage="); native_lineage_hex(lineage);
    serial_write(" since="); serial_hex(since); serial_write("\n");
}
static void native_lineage_stale(const native_request *req) {
    uint8_t current[16];
    serial_write("EIDOLON_NATIVE_FS_LINEAGE_STALE current_lineage=");
    if(efs_lineage(&fs,current,0)) serial_write("unavailable");
    else native_lineage_hex(current);
    serial_write(" id="); serial_hex(req->id);
    serial_write(" state=unknown"); native_lineage_suffix(req->lineage);
}
#if EIDOLON_NATIVE_BROKER_TEST
static int native_directory_prepared_cut(void *unused) {
    (void)unused;
    b_service_fs_fixture_stop();
    serial_write("EIDOLON_NATIVE_FS_FIXTURE broker stopped before directory publication\n");
    return 0;
}
static int native_fs_prepared_cut(void *unused) {
    (void)unused;
    serial_write("EIDOLON_NATIVE_FS_FIXTURE cut before superblock publication\n");
    return 0;
}
#endif
static int native_cap_publish(const native_request *req,efs_prepublished hook) {
    if(!efs_lineage_current(&fs,worker_sandbox.file_draft.target.lineage) ||
       !nf_target_writable(&fs,&worker_sandbox.file_draft.target) || !fs.dev.write || !fs.dev.flush ||
       efs_begin(&fs,"/")) return 0;
    int rc=worker_sandbox.file_draft.op==EI_CAP_WRITE
        ?efs_target_replace(&fs,&worker_sandbox.file_draft.target,worker_sandbox.file_draft.data,worker_sandbox.file_draft.n)
        :efs_target_write(&fs,&worker_sandbox.file_draft.target,worker_sandbox.file_draft.offset,worker_sandbox.file_draft.data,worker_sandbox.file_draft.n);
    if(!rc && nf_receipt_stage(&fs,req->lineage,req->id,worker_sandbox.file_draft.digest,gk_wall_ns(&boot_clock))==NF_RECEIPT_OK)
        rc=efs_commit(&fs,hook,0);
    else rc=EFS_STATE;
    efs_discard(&fs);
    return rc==EFS_OK;
}
static efs_rc native_directory_edit(const dir_edit *e) {
    char path[EFS_PATH],dest[EFS_PATH];
    if(!dir_child(worker_sandbox.dir_draft.anchor,e->name,dir_name_length(e->name),path)) return EFS_PATH_ERROR;
    if(e->op==EI_DIR_CREATE) {
        efs_rc rc=efs_create(&fs,path,EFS_FILE);
        return !rc && e->n?efs_replace(&fs,path,e->data,e->n):rc;
    }
    efs_rc rc=efs_single_file(&fs,1,path);
    if(rc) return rc;
    if(e->op==EI_DIR_REPLACE) return efs_replace(&fs,path,e->data,e->n);
    if(e->op!=EI_DIR_RENAME || !dir_child(worker_sandbox.dir_draft.anchor,(const char *)e->data,e->n,dest))
        return EFS_PATH_ERROR;
    return efs_rename(&fs,path,dest);
}
static const char *directory_edit_reason(efs_rc rc) {
    switch(rc) {
    case EFS_MISSING: return "source-or-parent-missing";
    case EFS_EXISTS: return "name-already-exists";
    case EFS_KIND: return "not-a-regular-file";
    case EFS_DENIED: return "denied";
    case EFS_LIMIT: return "filesystem-limit";
    case EFS_PATH_ERROR: return "invalid-name";
    case EFS_IO: return "storage-error";
    default: return "filesystem-refused";
    }
}
static int native_directory_publish(const native_request *req,efs_prepublished hook) {
    /* Refuse an uncommitted draft if intervening publication could change a
       relative binding. Exact receipt lookup precedes this fence. */
    const char *why=0;
    efs_info snapshot;
    if(!fs.dev.write || !fs.dev.flush) why="not-writable";
    else if(efs_directory_current(&fs,worker_sandbox.dir_draft.anchor,&worker_sandbox.dir_draft.target)) why="stale-grant";
    else if(worker_sandbox.workspace_snapshot && efs_snapshot_stat(&fs,worker_sandbox.workspace_snapshot,worker_sandbox.dir_draft.anchor,&snapshot))
        why="stale-workspace";
    else if(efs_generation(&fs)!=worker_sandbox.dir_draft.target.minimum_generation+worker_sandbox.dir_draft.saved)
        why="stale-generation";
    else if(efs_begin(&fs,"/")) why="draft-unavailable";
    if(why) {
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason="); serial_write(why); serial_write("\n");
        return 0;
    }
    for(unsigned i=0;i<worker_sandbox.dir_draft.count;i++) {
        const dir_edit *e=&worker_sandbox.dir_draft.edit[i];
        efs_rc rc=native_directory_edit(e);
        if(!rc) continue;
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED edit="); serial_hex_width(i+1,2);
        serial_write(" operation="); serial_write(e->op==EI_DIR_CREATE?"create":e->op==EI_DIR_REPLACE?"replace":"rename");
        serial_write(" reason="); serial_write(directory_edit_reason(rc)); serial_write(" rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
        return 0;
    }
    /* Consume the checkpoint in the same root as its edits and receipt. */
    if(worker_sandbox.dir_draft.saved && efs_unlink(&fs,WORKSPACE_FILE)) {
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=checkpoint-unavailable\n");
        return 0;
    }
    const unsigned receipt=nf_receipt_stage(&fs,req->lineage,req->id,worker_sandbox.dir_draft.digest,gk_wall_ns(&boot_clock));
    if(receipt!=NF_RECEIPT_OK) {
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=receipt-unavailable rc=");
        serial_hex_width(receipt,2); serial_write("\n");
        return 0;
    }
    const efs_rc rc=efs_commit(&fs,hook,0);
    /* A capacity refusal is before I/O, unlike an uncertain publication. */
    if(rc==EFS_LIMIT) {
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=");
        serial_write(fs.diag.reason==EFS_DIAG_SPACE?"no-data-space":"filesystem-limit");
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    }
    efs_discard(&fs);
    return rc==EFS_OK;
}
/* The readiness probe can remount. Check bare forms only after that
   single probe, and never retry a failed probe in the same command. */
static int native_lineage_required(const native_request *req) {
    if(req->qualified || !efs_lineage_changed(&fs)) return 0;
    uint8_t current[16];
    if(efs_lineage(&fs,current,0)) serial_write("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE\n");
    else {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_REQUIRED");
        native_lineage_suffix(current);
    }
    return 1;
}
static void native_fs_commit_ready(native_request req,int automatic) {
    if(!automatic && native_lineage_required(&req)) return;
    const int directory=worker_sandbox.dir_draft.sealed;
    const int capable=worker_sandbox.file_draft.sealed;
    const uint8_t *cap_lineage=directory?worker_sandbox.dir_draft.target.lineage:capable?worker_sandbox.file_draft.target.lineage:0;
    const int has_draft=cap_lineage || (worker_sandbox.tx.value && worker_sandbox.sealed);
    /* Retire a stale sealed draft before allowing any newer publication. */
    if(has_draft && !(cap_lineage?efs_lineage_current(&fs,cap_lineage):
                             es_transaction_current(&svc,worker_sandbox.owner,worker_sandbox.tx))) {
        if(cap_lineage) bytes(req.lineage,cap_lineage,16);
        else (void)es_transaction_lineage(&svc,worker_sandbox.owner,worker_sandbox.tx,req.lineage);
        sandbox_discard(&worker_sandbox);
        native_lineage_stale(&req); return;
    }
    if(automatic && efs_lineage(&fs,req.lineage,0)) {
        native_fs_status("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE",&req,0); return;
    }
    const uint8_t *digest=directory?worker_sandbox.dir_draft.digest:capable?worker_sandbox.file_draft.digest:has_draft?worker_sandbox.draft_digest:0;
    uint64_t generation,highest,time;
    unsigned rc=nf_receipt(&fs,req.lineage,req.id,digest,&generation,&highest,&time);
    const int current=efs_lineage_current(&fs,req.lineage);
    if(rc==NF_RECEIPT_OK) {
        native_receipt_status("EIDOLON_NATIVE_FS_RECEIPT",&req,generation,rc,time);
        if(has_draft && current) sandbox_discard(&worker_sandbox);
        return;
    }
    if(rc==NF_RECEIPT_CONFLICT) {
        native_receipt_status("EIDOLON_NATIVE_FS_CONFLICT",&req,0,rc,0); return;
    }
    if(!current) { native_lineage_stale(&req); return; }
    if(rc==NF_RECEIPT_RETIRED) {
        native_fs_status(efs_lineage_changed(&fs)?"EIDOLON_NATIVE_FS_LIMIT":
                         "EIDOLON_NATIVE_FS_RETIRED",&req,0); return;
    }
    if(rc!=NF_RECEIPT_ABSENT || !has_draft || (automatic && highest>=UINT64_C(9007199254740991))) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED no authorized sealed draft or storage unavailable",&req,0);
        return;
    }
    if(!worker_sandbox.dir_draft.saved) {
        /* Do not let another draft take the checkpoint's receipt ID.
           Lookup/replay above stays available without altering the disk. */
        efs_info checkpoint;
        const efs_rc stored=efs_stat(&fs,0,0,WORKSPACE_FILE,&checkpoint);
        if(stored!=EFS_MISSING) {
            native_fs_status(stored?"EIDOLON_NATIVE_FS_NOT_PUBLISHED checkpoint unavailable":
                                     "EIDOLON_NATIVE_FS_NOT_PUBLISHED saved workspace pending",&req,0);
            return;
        }
    }
    if(automatic) req.id=highest+1;
    unsigned cut=0;
    efs_prepublished hook=0;
#if EIDOLON_NATIVE_BROKER_TEST
    cut=fs_commit_cut; fs_commit_cut=0;
    if(cut==B_BEFORE) { hook=directory?native_directory_prepared_cut:native_fs_prepared_cut; cut=0; }
#endif
    if(!b_service_fs_begin(NATIVE_FS_COMMIT,cut)) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED broker unavailable",&req,0); return;
    }
    int published=directory?native_directory_publish(&req,hook):capable?native_cap_publish(&req,hook):
        nf_receipt_stage(&fs,req.lineage,req.id,digest,gk_wall_ns(&boot_clock))==NF_RECEIPT_OK &&
        !es_publish(&svc,worker_sandbox.owner,worker_sandbox.tx,hook,0);
    int acknowledged=b_service_fs_end(NATIVE_FS_COMMIT,cut);
    sandbox_discard(&worker_sandbox);
    if(!acknowledged || !efs_generation(&fs))
        native_fs_status("EIDOLON_NATIVE_FS_QUERY_REQUIRED",&req,0);
    else if(!published) native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED",&req,0);
    else {
        serial_write("EIDOLON_GUEST_PUBLISHED generation=");
        serial_hex_width(efs_generation(&fs),4);
        serial_write(" id="); serial_hex(req.id); native_lineage_suffix(req.lineage);
    }
}
static void native_fs_commit(native_request req,int automatic) {
    if(!b_service_fs_ready()) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED storage unavailable",&req,0); return;
    }
    native_fs_commit_ready(req,automatic);
}
static void native_fs_query(const native_request *req) {
    uint64_t generation,highest,time;
    if(!b_service_fs_ready()) {
        native_receipt_status("EIDOLON_NATIVE_FS_STORAGE",req,0,NF_RECEIPT_STORAGE,0); return;
    }
    if(native_lineage_required(req)) return;
    unsigned rc=nf_receipt(&fs,req->lineage,req->id,0,&generation,&highest,&time);
    const int current=efs_lineage_current(&fs,req->lineage);
    native_receipt_status(rc==NF_RECEIPT_OK?"EIDOLON_NATIVE_FS_RECEIPT":
        rc==NF_RECEIPT_ABSENT?(current?"EIDOLON_NATIVE_FS_ABSENT":"EIDOLON_NATIVE_FS_UNRESOLVED"):
        rc==NF_RECEIPT_RETIRED?(current?"EIDOLON_NATIVE_FS_RETIRED":"EIDOLON_NATIVE_FS_UNRESOLVED"):
        "EIDOLON_NATIVE_FS_STORAGE",
        req,generation,rc,time);
}
static void native_fs_command(const char *cmd) {
    if(equals(cmd,"lineage")) { native_lineage_command(); return; }
    if(equals(cmd,"commit")) { native_fs_commit((native_request){0},1); return; }
    const int commit=prefix(cmd,"commit ");
    native_request req;
    if(!request_parse(cmd+(commit?7:8),&req)) {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_INVALID\n"); return;
    }
    if(commit) native_fs_commit(req,0);
    else native_fs_query(&req);
}
/* A sealed checkpoint is one controller-owned file. Its compact wire form
 * contains no pointers, native padding, capabilities, or user-supplied path
 * authority beyond the recorded anchor and canonical relative operands. */
enum { WS_HEADER=160, WS_EDIT=8+EI_PATH, WS_HASH=32,
       WS_MAX=WS_HEADER+DIR_DRAFT_OPS*(WS_EDIT+EI_DATA)+WS_HASH };
static uint8_t workspace_record[WS_MAX];
static void ws_put(uint8_t *p,unsigned n,uint64_t v) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(i*8));
}
static uint64_t ws_get(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static int ws_same(const uint8_t *p,const uint8_t *q,size_t n) {
    for(size_t i=0;i<n;i++) if(p[i]!=q[i]) return 0;
    return 1;
}
static size_t workspace_encode(uint64_t id) {
    uint8_t *b=workspace_record;
    const efs_target *t=&worker_sandbox.dir_draft.target;
    clear(b,WS_MAX);
    bytes(b,"EIDWSP01",8);
    ws_put(b+8,8,id); ws_put(b+16,8,t->minimum_generation);
    bytes(b+24,t->volume,16); bytes(b+40,t->lineage,16);
    bytes(b+56,t->root.bytes,16); bytes(b+72,t->object.bytes,16);
    bytes(b+88,worker_sandbox.dir_draft.anchor,dir_name_length(worker_sandbox.dir_draft.anchor)+1);
    /* Anchor occupies 72 bytes: count is implied by the exact size. */
    unsigned pos=WS_HEADER;
    for(unsigned i=0;i<worker_sandbox.dir_draft.count;i++) {
        const dir_edit *e=&worker_sandbox.dir_draft.edit[i];
        ws_put(b+pos,4,e->op==EI_DIR_CREATE?1:e->op==EI_DIR_REPLACE?2:3);
        ws_put(b+pos+4,4,e->n);
        bytes(b+pos+8,e->name,dir_name_length(e->name)+1);
        bytes(b+pos+WS_EDIT,e->data,e->n);
        pos+=WS_EDIT+e->n;
    }
    tw_hash(b,pos,b+pos);
    return pos+WS_HASH;
}
/* Inspect without touching the resident batch. Only publish asks to
 * populate it, after checking there is no other draft to preserve. */
static efs_rc workspace_load(uint64_t *id,efs_target *t,char anchor[EI_PATH],int stage) {
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,WORKSPACE_FILE,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size<WS_HEADER+WS_EDIT+WS_HASH || info.size>WS_MAX)
        return EFS_FORMAT;
    rc=efs_single_file(&fs,0,WORKSPACE_FILE);
    if(rc) return rc;
    uint8_t *b=workspace_record;
    size_t got=0;
    rc=efs_read(&fs,0,WORKSPACE_FILE,0,b,(size_t)info.size,&got);
    if(rc) return rc;
    if(got!=info.size || !ws_same(b,(const uint8_t *)"EIDWSP01",8)) return EFS_FORMAT;
    uint8_t digest[32];
    const unsigned end=(unsigned)got-WS_HASH;
    tw_hash(b,end,digest);
    if(!ws_same(digest,b+end,sizeof(digest))) return EFS_FORMAT;
    const uint64_t base=ws_get(b+16,8);
    *id=ws_get(b+8,8);
    if(!*id || *id>UINT64_C(9007199254740991) || !base || base>=UINT64_MAX-1) return EFS_FORMAT;
    const char *record_anchor=(const char *)b+88;
    size_t len=dir_name_length(record_anchor);
    if(!len || (!equals(record_anchor,"/work") && !prefix(record_anchor,"/work/"))) return EFS_FORMAT;
    bytes(anchor,record_anchor,len+1);
    t->minimum_generation=base;
    bytes(t->volume,b+24,16); bytes(t->lineage,b+40,16);
    bytes(t->root.bytes,b+56,16); bytes(t->object.bytes,b+72,16);
    if(stage) {
        worker_sandbox.dir_draft.target=*t;
        bytes(worker_sandbox.dir_draft.anchor,anchor,len+1);
        nf_dir_seed(worker_sandbox.dir_draft.digest,t,anchor,1);
    }
    unsigned count=0;
    for(unsigned pos=WS_HEADER;pos<end;count++) {
        if(end-pos<WS_EDIT || count==DIR_DRAFT_OPS) return EFS_FORMAT;
        const uint64_t tag=ws_get(b+pos,4), n=ws_get(b+pos+4,4);
        const char *name=(const char *)b+pos+8;
        const char *data=(const char *)b+pos+WS_EDIT;
        char child[EFS_PATH];
        len=dir_name_length(name);
        if(tag<1 || tag>3 || n>EI_DATA || n>end-pos-WS_EDIT ||
           !dir_child(anchor,name,len,child) ||
           (tag==3 && (n>=EI_PATH || !dir_child(anchor,data,(size_t)n,child))))
            return EFS_FORMAT;
        if(stage) {
            dir_edit *e=&worker_sandbox.dir_draft.edit[count];
            e->op=tag==1?EI_DIR_CREATE:tag==2?EI_DIR_REPLACE:EI_DIR_RENAME;
            e->n=(unsigned)n;
            bytes(e->name,name,len+1); bytes(e->data,data,(size_t)n);
            nf_dir_digest(worker_sandbox.dir_draft.digest,e->op,e->name,e->data,e->n);
        }
        pos+=WS_EDIT+(unsigned)n;
    }
    if(stage) {
        worker_sandbox.dir_draft.count=count;
        worker_sandbox.dir_draft.sealed=worker_sandbox.dir_draft.saved=1;
    }
    return EFS_OK;
}
static int workspace_base_current(const efs_target *t,const char *anchor,unsigned saved) {
    return t->minimum_generation && t->minimum_generation<UINT64_MAX-1 &&
        efs_generation(&fs)==t->minimum_generation+saved &&
        efs_directory_current(&fs,anchor,t)==EFS_OK;
}
static void workspace_refused(const char *reason,efs_rc rc) {
    serial_write("EIDOLON_WORKSPACE_REFUSED reason="); serial_write(reason);
    serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
}
#if EIDOLON_NATIVE_BROKER_TEST
static unsigned ws_test_fence, ws_test_flushes, ws_test_park;
static int (*ws_test_flush_real)(void *);
static int ws_test_flush(void *ctx) {
    const int ok=ws_test_flush_real(ctx);
    if(!ok || ++ws_test_flushes!=ws_test_fence) return ok;
    if(ws_test_park) {
        serial_write(ws_test_fence==1?"EIDOLON_WORKSPACE_FIXTURE parked after prepare fence\n":
                                     "EIDOLON_WORKSPACE_FIXTURE parked after selection fence\n");
        /* Nothing can reach the next write or controller reply. The
           harness kills the whole VM and boots from the same raw disk. */
        for(;;) __asm__ volatile("cli; hlt":::"memory");
    }
    serial_write(ws_test_fence==1?"EIDOLON_WORKSPACE_FIXTURE lost prepare fence acknowledgement\n":
                                 "EIDOLON_WORKSPACE_FIXTURE lost selection fence acknowledgement\n");
    return 0;
}
#endif
static efs_rc workspace_commit(void) {
#if EIDOLON_NATIVE_BROKER_TEST
    if(ws_test_fence && fs.dev.flush) {
        /* Let the actual NVMe fence finish, then lose its acknowledgement.
           Fence 1 prepares the tree; fence 2 has selected it on disk. */
        ws_test_flush_real=fs.dev.flush;
        ws_test_flushes=0;
        fs.dev.flush=ws_test_flush;
        const efs_rc rc=efs_commit(&fs,0,0);
        fs.dev.flush=ws_test_flush_real;
        ws_test_flush_real=0;
        ws_test_fence=ws_test_park=0;
        return rc;
    }
#endif
    return efs_commit(&fs,0,0);
}
static void workspace_save(const native_request *req) {
    efs_info info;
    if(!worker_sandbox.workspace_snapshot || !worker_sandbox.dir_draft.sealed || !workspace_base_current(&worker_sandbox.dir_draft.target,worker_sandbox.dir_draft.anchor,0) ||
       efs_snapshot_stat(&fs,worker_sandbox.workspace_snapshot,worker_sandbox.dir_draft.anchor,&info)) {
        workspace_refused("no-current-sealed-workspace",EFS_STALE); return;
    }
    if(!efs_lineage_current(&fs,req->lineage)) { native_lineage_stale(req); return; }
    efs_rc rc=efs_stat(&fs,0,0,WORKSPACE_FILE,&info);
    if(rc!=EFS_MISSING) {
        workspace_refused(rc?"checkpoint-unavailable":"checkpoint-exists",rc?rc:EFS_EXISTS); return;
    }
    uint64_t gen,highest,time;
    if(nf_receipt(&fs,req->lineage,req->id,worker_sandbox.dir_draft.digest,&gen,&highest,&time)!=NF_RECEIPT_ABSENT) {
        workspace_refused("operation-id-unavailable",EFS_STATE); return;
    }
    const size_t n=workspace_encode(req->id);
    const char *why="not-saved";
    rc=efs_begin(&fs,"/");
    if(!rc) {
        rc=efs_create(&fs,"/system",EFS_DIR);
        if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,WORKSPACE_FILE,EFS_FILE);
        if(!rc) rc=efs_replace(&fs,WORKSPACE_FILE,workspace_record,n);
        if(!rc) {
            rc=workspace_commit();
            if(rc==EFS_LIMIT && fs.diag.reason==EFS_DIAG_SPACE) why="no-data-space";
        }
        efs_discard(&fs);
    }
    clear(workspace_record,sizeof(workspace_record));
    if(!rc) {
        sandbox_discard(&worker_sandbox);
        native_fs_status("EIDOLON_WORKSPACE_SAVED",req,efs_generation(&fs));
    } else if(!efs_generation(&fs)) {
        sandbox_discard(&worker_sandbox); /* save might have reached disk: do not leave a live twin */
        native_fs_status("EIDOLON_WORKSPACE_SAVE_UNKNOWN use workspace status",req,0);
    } else workspace_refused(why,rc);
}
static void workspace_command(const char *cmd) {
    if(!b_service_fs_ready()) { workspace_refused("storage-unavailable",EFS_STATE); return; }
    native_request req;
    if(prefix(cmd,"workspace save ")) {
        if(!request_parse(cmd+15,&req)) { workspace_refused("invalid-id",EFS_PATH_ERROR); return; }
        if(!native_lineage_required(&req)) workspace_save(&req);
        return;
    }
    const int status=equals(cmd,"workspace status");
    if(!status && worker_draft_pending(&worker_sandbox)) { workspace_refused("other-draft-pending",EFS_STATE); return; }
    if(equals(cmd,"workspace drop")) {
        /* A damaged record is droppable, but this command is not a
           generic unlink for an unexpected namespace binding. */
        efs_rc rc=efs_single_file(&fs,0,WORKSPACE_FILE);
        if(rc) {
            workspace_refused(rc==EFS_KIND?"checkpoint-not-file":
                              rc==EFS_MISSING?"no-saved-workspace":"checkpoint-unavailable",rc);
            return;
        }
        rc=efs_begin(&fs,"/");
        if(!rc) {
            rc=efs_unlink(&fs,WORKSPACE_FILE);
            if(!rc) rc=workspace_commit();
            efs_discard(&fs);
        }
        if(!rc) serial_write("EIDOLON_WORKSPACE_DROPPED\n");
        else if(!efs_generation(&fs)) serial_write("EIDOLON_WORKSPACE_DROP_UNKNOWN use workspace status\n");
        else workspace_refused("not-dropped",rc);
        return;
    }
    if(!status && (!prefix(cmd,"workspace publish ") || !request_parse(cmd+18,&req))) {
        workspace_refused("invalid-command-or-id",EFS_PATH_ERROR); return;
    }
    if(!status && native_lineage_required(&req)) return;
    uint64_t id=0;
    efs_target target={0};
    char anchor[EI_PATH];
    efs_rc rc=workspace_load(&id,&target,anchor,!status);
    clear(workspace_record,sizeof(workspace_record));
    if(rc) workspace_refused(rc==EFS_MISSING?"no-saved-workspace":"checkpoint-unreadable",rc);
    else if(status) {
        native_request stored={.id=id};
        bytes(stored.lineage,target.lineage,16);
        native_fs_status(workspace_base_current(&target,anchor,1)?
                         "EIDOLON_WORKSPACE_PENDING":"EIDOLON_WORKSPACE_STALE",
                         &stored,target.minimum_generation+1);
    } else if(req.id!=id || !ws_same(req.lineage,target.lineage,16))
        workspace_refused("different-operation",EFS_DENIED);
    else if(!workspace_base_current(&target,anchor,1)) workspace_refused("stale-base",EFS_STALE);
    else native_fs_commit_ready(req,0);
    if(!status) clear(&worker_sandbox.dir_draft,sizeof(worker_sandbox.dir_draft));
}
#endif
#ifdef EIDOLON_GUEST_NATIVE
#ifdef EIDOLON_NATIVE_BROKER_FS
#define NATIVE_CAP_HELP " | eid-cap PATH | eid-cap-rw PATH | eid-cap-dir PATH | eid-workspace PATH | workspace status / save ID[@LINEAGE] / publish ID[@LINEAGE] / drop | lineage | commit ID[@LINEAGE] | receipt ID[@LINEAGE]"
#else
#define NATIVE_CAP_HELP ""
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
#define NATIVE_RUN_HELP " | run [--grant LIST] [--time MS] [--memory BYTES] /work/PATH [ARG...] | launch receipts"
#else
#define NATIVE_RUN_HELP ""
#endif
#define NATIVE_HELP " | time | entropy | namespace enable | timestamps enable | identity PATH | stat PATH | ls [--ids] [PATH] | find NAME | elf check PATH" NATIVE_RUN_HELP " | log [N] | log save | log saved [N] | log autosave on / off | keyboard layout [uk / us] | interrupts | storage | memory | settings [reset / sandbox NAME] | set / unset [sandbox NAME] KEY [VALUE] | eid [PROFILE] | crash [enable / test]" NATIVE_CAP_HELP
static void serial_dec(uint64_t v,unsigned width) {
    char b[21];
    unsigned n=0;
    do { b[n++]=(char)('0'+v%10); v/=10; } while(v || n<width);
    char one[2]={0,0};
    while(n) { one[0]=b[--n]; serial_write(one); }
}
static void serial_signed(int64_t v) {
    if(v<0) { serial_write("-"); serial_dec((uint64_t)0-(uint64_t)v,1); }
    else serial_dec((uint64_t)v,1);
}
/* ISO 8601 UTC. The wall clock only produces years 1 to 9999. */
static void serial_utc(int64_t t) {
    clk_civil c;
    clk_civil_from_unix(t,&c,0,0);
    serial_dec((uint64_t)c.year,4); serial_write("-"); serial_dec(c.month,2);
    serial_write("-"); serial_dec(c.day,2); serial_write("T"); serial_dec(c.hour,2);
    serial_write(":"); serial_dec(c.minute,2); serial_write(":"); serial_dec(c.second,2);
    serial_write("Z");
}
static void time_report(const char *prefix) {
    int64_t s;
    uint32_t ns;
    serial_write(prefix);
    if(clk_wall(&boot_clock,&s,&ns)) {
        serial_utc(s); serial_write(" unix="); serial_signed(s);
    } else serial_write("unavailable");
    serial_write(" monotonic_ns=");
    if(boot_clock.calibrated) serial_dec(clk_monotonic_ns(&boot_clock),1);
    else serial_write("unavailable");
    serial_write("\n");
}
static void entropy_report(const char *prefix) {
    serial_write(prefix); serial_write("source="); serial_write(ent_source_name(boot_entropy.source));
    serial_write(" status="); serial_write(ent_status_name(boot_entropy.status));
    serial_write(" samples="); serial_dec(boot_entropy.samples,1);
}
/* Sleep until any interrupt, or about 30 ms: HPET timer 0 when it is
   routed, else a local APIC one-shot. A tick that expires as the timer is
   stopped is taken here, in kernel mode, so it cannot end a program's next
   slice. A USB keyboard raises no interrupt; its controller queues key
   reports by itself (src/usb_keyboard.c), so 30 ms only bounds latency. */
static void timed_sleep_for(unsigned ns,unsigned apic_ticks) {
    if(hpet_ready) {
        hpet_arm(&hpet,ns);
        __asm__ volatile("sti; hlt; cli":::"memory");
        hpet_disarm(&hpet);
    } else {
        apic[0x320/4]=64;
        apic[0x380/4]=apic_ticks;
        __asm__ volatile("sti; hlt; cli":::"memory");
        apic[0x380/4]=0;
    }
    __asm__ volatile("sti; nop; cli":::"memory");
}
static void timed_sleep(void) {
    timed_sleep_for(30000000,2000000);
}
/* storage.interrupts applies once routing is known. */
#ifdef EIDOLON_AP_EXEC
static void background_idle(void) {
    /* AP completion IPIs wake this early; the timer also services polled
       input, pool-period rollover and AP watchdogs without busy polling. */
    apic[0x320/4]=64;
    apic[0x380/4]=30000;
    ++background_halts;
    __asm__ volatile("sti; hlt; cli":::"memory");
    apic[0x380/4]=0;
    __asm__ volatile("sti; nop; cli":::"memory");
}
#endif
static void storage_interrupts(unsigned on) {
    if(!irq_ready) return;
    nvme_idle=timed_sleep;
    (void)nvme_irq_set((int)on);
}
/* GU_KEY for a native program (see guest_abi.h). */
static uint64_t key_call(gu_sandbox *sandbox,uint64_t op,uint64_t arg,uint8_t *reply) {
    if(op==GU_KEY_LAYOUT) return console_layout()==KBD_UK;
    if(op==GU_KEY_CAPTURE) {
        const int ready=console_keyboard_ready();
        const int routed=sandbox_capture(sandbox,ready && arg);
        return (uint64_t)(ready && routed);
    }
    if(op!=GU_KEY_NEXT || arg>GU_KEY_WAIT_MAX || !sandbox->key_captured) return 0;
    const uint64_t wait_ns=arg*UINT64_C(1000000);
    const uint64_t start=boot_clock.calibrated?clk_monotonic_ns(&boot_clock):0;
    kbd_event e;
    for(;;) {
        if(console_event(&e)) break;
        if(!boot_clock.calibrated || clk_monotonic_ns(&boot_clock)-start>=wait_ns) return 0;
        if(input_expired()) return 0;
        console_flush();
        /* With IRQ1 routed a key wakes the HLT, and a short one-shot of the
           local APIC timer wakes it to notice the deadline; otherwise poll.
           Serial input does not end the wait. */
        if(irq_keyboard_routed || console_usb_keyboard()) timed_sleep();
        else __asm__ volatile("pause");
    }
    gu_key k;
    clear(&k,sizeof(k));
    k.key=e.key; k.down=e.down; k.mods=e.mods; k.text_len=e.text_len;
    bytes(k.text,e.text,sizeof(k.text));
    const char *name=kbd_key_name(e.key);
    for(unsigned i=0;name[i] && i<sizeof(k.name)-1;i++) k.name[i]=name[i];
    _Static_assert(sizeof(k)<=EI_DATA,"key reply fits the mailbox");
    bytes(reply,&k,sizeof(k));
    return 1;
}
/* MMIO that the firmware memory map does not describe as RAM. */
static int outside_ram(uint64_t base,uint64_t len) {
    const eidolon_handoff *h=eidolon_boot_handoff;
    const uint8_t *map=h->memory_map;
    for(size_t at=0;at+40<=h->map_bytes;at+=h->descriptor_bytes) {
        const uint8_t *row=map+at;
        uint32_t type; uint64_t start,pages;
        bytes(&type,row,4); bytes(&start,row+8,8); bytes(&pages,row+24,8);
        if(type==0 || type==11) continue; /* reserved or MMIO */
        if(pages>(UINT64_MAX-start)/4096) return 0;
        if(start<base+len && base<start+pages*4096) return 0;
    }
    return 1;
}
static settings gk_settings; /* defined with the settings code below */
/* F1, first step: route ISA IRQ1 (keyboard) and IRQ4 (COM1) through the
   I/O APIC that the MADT describes. Without a valid route, input stays
   polled exactly as before. */
static void irq_boot(void) {
    const eidolon_irq_routing *r=&eidolon_boot_handoff->irq;
    const console_status *c=console_state();
    const char *why=0;
    volatile uint32_t *io=0;
    unsigned entries=0;
    if(r->status<0) why="no-madt";
    else if(!r->status) why="malformed-madt";
    else if(r->lapic_base!=UINT32_C(0xfee00000)) why="local-apic-moved";
    else if(!r->ioapic_base || (r->ioapic_base&0x3ff) || !outside_ram(r->ioapic_base,0x20))
        why="ioapic-address";
    else {
        io=(volatile uint32_t *)(uintptr_t)r->ioapic_base;
        entries=ioapic_entries(io);
        if(entries<16 || ioapic_read(io,0)==UINT32_MAX) why="ioapic-unreadable";
    }
    const char *keyboard="none", *serial_reason="";
    if(!why) {
        /* Mask every pin first: this kernel polls everything else. */
        for(unsigned i=0;i<entries;i++) ioapic_write(io,(uint8_t)(0x10+2*i),IOAPIC_MASKED);
        const uint8_t self=(uint8_t)(apic[0x20/4]>>24);
        /* Only edge-triggered ISA routes: the kernel-mode wake only sends
           EOI, so a level-triggered line that stayed asserted until its
           device was drained would interrupt again at once, forever.
           Such a source stays polled. */
        const unsigned serial_level=!ioapic_isa_routable(r->isa_flags[4]);
        const uint64_t serial=serial_level?0:ioapic_entry(IRQ_SERIAL,r->isa_flags[4],self);
        if(serial_level) serial_reason=" (level-triggered)";
        if(serial && ioapic_route(io,r->ioapic_gsi_base,r->isa_gsi[4],serial)) {
            x86_out8(0x3f8+1,0x01);  /* IER: received data available */
            x86_out8(0x3f8+4,0x0b);  /* MCR: DTR, RTS and OUT2 (the IRQ gate) */
            irq_serial_routed=1;
        }
        if(c->keyboard==CK_READY) {
            keyboard="polled"; /* firmware left IRQ1 off; we do not reconfigure */
            const unsigned key_level=!ioapic_isa_routable(r->isa_flags[1]);
            if(key_level) keyboard="polled (level-triggered)";
            const uint64_t key=key_level?0:ioapic_entry(IRQ_KEYBOARD,r->isa_flags[1],self);
            if(c->keyboard_irq && key && ioapic_route(io,r->ioapic_gsi_base,r->isa_gsi[1],key)) {
                irq_keyboard_routed=1;
                keyboard="irq";
            }
        }
        irq_idle=irq_serial_routed && (c->keyboard!=CK_READY || irq_keyboard_routed);
        /* HPET: the counter must move, and keep moving through a 20 ms
           cross-check of the PIT-calibrated TSC bounded by 200 ms of TSC
           time, before timer 0 is routed; a stalled counter is reported
           and never used (timed sleeps keep the local APIC one-shot). */
        if(r->hpet_base && outside_ram(r->hpet_base,0x400) && hpet_init(&hpet,(uintptr_t)r->hpet_base)) {
            hpet_stalled=!hpet_advances();
            if(!hpet_stalled && boot_clock.calibrated) {
                const uint64_t ticks=hpet_ticks(hpet.period_fs,20000000);
                const uint64_t h0=hpet_counter(&hpet), t0=gk_tsc();
                while(!hpet_stalled && hpet_counter(&hpet)-h0<ticks) {
                    if(gk_tsc()-t0>boot_clock.hz/5) hpet_stalled=1;
                    __asm__ volatile("pause");
                }
                if(!hpet_stalled) {
                    const uint64_t dt=gk_tsc()-t0, dh=hpet_counter(&hpet)-h0;
                    const uint64_t ns=dh*hpet.period_fs/UINT64_C(1000000); /* about 2e7 */
                    const uint64_t hz=ns?dt*UINT64_C(1000000000)/ns:0;
                    hpet_ppm=hz && boot_clock.hz?((int64_t)hz-(int64_t)boot_clock.hz)*1000000/
                                                 (int64_t)boot_clock.hz:0;
                }
            }
            /* Q35 routes PCI INTx to GSIs 16–23; do not program one of
               those as an edge-triggered timer. Also keep the legacy
               timer, keyboard, cascade, serial and RTC inputs free. */
            uint32_t avoid=UINT32_C(0x00ff0000);
            static const unsigned legacy[]={0,1,2,4,8};
            for(unsigned i=0;i<sizeof(legacy)/sizeof(*legacy);i++) {
                const uint32_t gsi=r->isa_gsi[legacy[i]];
                avoid|=UINT32_C(1)<<legacy[i];
                if(gsi<32) avoid|=UINT32_C(1)<<gsi;
            }
            const unsigned route=hpet_stalled?32:hpet_pick_route(hpet.route_caps,avoid,
                                        r->ioapic_gsi_base,ioapic_entries(io));
            const uint64_t entry=ioapic_entry(IRQ_HPET,0,self);
            if(route<32 && route>=r->ioapic_gsi_base &&
               ioapic_route(io,r->ioapic_gsi_base,route,entry)) {
                hpet.route=route;
                hpet_ready=1;
            }
        }
        irq_ready=1;
    }
    KLOG_BEGIN(LOG_KERNEL,why?LOG_WARN:LOG_INFO);
    if(why) { serial_write("EIDOLON_INTERRUPTS polled reason="); serial_write(why); }
    else {
        serial_write("EIDOLON_INTERRUPTS ioapic="); serial_hex_width(r->ioapic_base,8);
        serial_write(" entries="); serial_dec(entries,1);
        serial_write(" keyboard="); serial_write(keyboard);
        if(irq_keyboard_routed) { serial_write(" gsi="); serial_dec(r->isa_gsi[1],1); }
        serial_write(irq_serial_routed?" serial=irq gsi=":" serial=polled");
        if(irq_serial_routed) serial_dec(r->isa_gsi[4],1);
        else serial_write(serial_reason);
        serial_write(irq_idle?" idle=hlt":" idle=poll");
    }
    serial_write("\n");
    KLOG_END();
    KLOG_BEGIN(LOG_CLOCK,LOG_INFO);
    if(!hpet.base) serial_write("EIDOLON_HPET none\n");
    else {
        serial_write("EIDOLON_HPET base="); serial_hex_width((uintptr_t)hpet.base,8);
        serial_write(" period_fs="); serial_dec(hpet.period_fs,1);
        serial_write(" timers="); serial_dec(hpet.timers,1);
        serial_write(hpet.wide?" counter=64":" counter=32");
        if(hpet_ready) { serial_write(" timer0=gsi"); serial_dec(hpet.route,1); }
        else serial_write(hpet_stalled?" timer0=unused counter=stalled":" timer0=unrouted");
        serial_write(" tsc_ppm="); serial_signed(hpet_ppm);
        serial_write("\n");
    }
    KLOG_END();
    storage_interrupts(setting_get(&gk_settings,SET_STORAGE_INTERRUPTS,SETTINGS_SYSTEM,0));
    nvme_stats n;
    KLOG_BEGIN(LOG_STORAGE,LOG_INFO);
    if(nvme_status(&n)) {
        serial_write("EIDOLON_STORAGE_INTERRUPTS ");
        serial_write(n.irq?"msix":n.msix?"polled (setting)":"polled (no msix)");
        serial_write(n.crash_queue?" crash_queue=2\n":" crash_queue=none\n");
    } else serial_write("EIDOLON_STORAGE_INTERRUPTS none\n");
    KLOG_END();
}
/* Crash dumps (plan section 13, milestone 3) in the EidolonFS crash area:
   block 0 is a header, the text follows. The fault path writes them with
   the storage device directly, never through the filesystem, and the next
   boot imports them into /system/crash/BOOT and clears the header. */
enum { CRASH_TEXT=(EFS_CRASH_BLOCKS-1)*EFS_BLOCK };
static _Alignas(EFS_BLOCK) uint8_t crash_head[EFS_BLOCK], crash_text[CRASH_TEXT];
static size_t crash_used;
static uint64_t crash_base;
static efs_device crash_dev;
static unsigned crash_ready, crash_holding, crash_queue;
static const char *maintenance_fenced(void);
static void crash_put(const char *t,size_t n) {
    for(size_t i=0;i<n && crash_used<CRASH_TEXT;i++) crash_text[crash_used++]=(uint8_t)t[i];
}
static void crash_str(const char *t) { size_t n=0; while(t[n]) ++n; crash_put(t,n); }
static void crash_hex(const char *label,uint64_t v) {
    static const char digits[]="0123456789abcdef";
    char b[16];
    for(unsigned i=0;i<16;i++) b[i]=digits[(v>>(60-4*i))&15];
    crash_str(label); crash_put(b,16);
}
static void crash_le(uint8_t *p,uint64_t v,unsigned n) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(8*i));
}
static uint64_t crash_get(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
/* Who owns which frames, for `memory` and optional post-save output. */
#ifdef EIDOLON_FRAME_SEED
static const char *owner_label(uint64_t owner) {
    if(owner==FRAME_SEED_RECOVERY_OWNER) return "recovery";
    if(owner==FRAME_SEED_NVME_OWNER) return "nvme";
    if(owner>=FRAME_SEED_BROKER_BASE) return "broker";
    if(owner>=(UINT64_C(1)<<62)) return "dynamic";
    return "account";
}
#endif
static void memory_summary(void (*out)(const char *),void (*hex)(const char *,uint64_t),
                           void (*dec)(const char *,uint64_t)) {
#ifdef EIDOLON_FRAME_SEED
    static fp_owner_row rows[16];
    fp_summary sum;
    if(!frame_seed_summary(&sum,rows,16)) { out("frames inconsistent\n"); return; }
    dec("frames total=",sum.frames); dec(" runs=",sum.runs); dec(" free=",sum.fresh+sum.zero);
    dec(" owned=",sum.owned); dec(" quarantined=",sum.quarantined); dec(" dirty=",sum.dirty);
    dec(" dma=",sum.dma); dec(" loaned=",sum.loaned); dec(" owners=",sum.owners);
    out("\n");
    const unsigned shown=sum.owners-sum.more;
    for(unsigned i=0;i<shown;i++) {
        hex("owner ",rows[i].owner); out(" "); out(owner_label(rows[i].owner));
        dec(" owned=",rows[i].owned); dec(" quarantined=",rows[i].quarantined);
        dec(" dirty=",rows[i].dirty); dec(" dma=",rows[i].dma); dec(" loaned=",rows[i].loaned);
        out("\n");
    }
    if(sum.more) { dec("owners not shown=",sum.more); out("\n"); }
#else
    (void)hex; (void)dec;
    out("frames none (no frame pool in this image)\n");
#endif
}
static void mem_out(const char *t) { serial_write(t); }
static void mem_hex(const char *l,uint64_t v) { serial_write(l); serial_hex_width(v,16); }
static void mem_dec(const char *l,uint64_t v) { serial_write(l); serial_dec(v,1); }
static void memory_command(void) { memory_summary(mem_out,mem_hex,mem_dec); }
_Noreturn void gu_crash(const struct frame *t) {
    static unsigned entered;
    /* The fault may have happened inside the framebuffer mapping or
       log sink. Never reenter either one on the fatal path. */
    serial_capture=0;
    serial_mirror=0;
    if(entered++) {
        x86_out8(0xcf9,6);
        for(;;) __asm__ volatile("cli; hlt");
    }
    uint64_t cr2,cr3;
    __asm__ volatile("mov %%cr2,%0; mov %%cr3,%1":"=r"(cr2),"=r"(cr3));
    crash_used=0;
    crash_str("EIDOLON_CRASH");
    crash_hex(" boot=",klog_boot); crash_hex(" vector=",t->vec); crash_hex(" error=",t->error);
    crash_hex(" rip=",t->rip); crash_hex(" cs=",t->cs); crash_hex(" rflags=",t->flags);
    crash_hex(" rsp=",t->rsp); crash_hex(" ss=",t->ss); crash_hex(" cr2=",cr2); crash_hex(" cr3=",cr3);
    crash_str("\nregisters");
    const uint64_t r[15]={t->rax,t->rbx,t->rcx,t->rdx,t->rbp,t->rsi,t->rdi,t->r8,t->r9,t->r10,
                          t->r11,t->r12,t->r13,t->r14,t->r15};
    static const char *const names[15]={" rax="," rbx="," rcx="," rdx="," rbp="," rsi="," rdi=",
        " r8="," r9="," r10="," r11="," r12="," r13="," r14="," r15="};
    for(unsigned i=0;i<15;i++) crash_hex(names[i],r[i]);
    /* The saved RSP is evidence, not proof that its memory is mapped. */
    crash_hex("\nstack rsp=",t->rsp);
    crash_str("\nlog\n");
    char line[LOG_TEXT+256];
    uint64_t seq=klog.next>32?klog.next-32:1;
    if(seq<log_first(&klog)) seq=log_first(&klog);
    for(;seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        const size_t n=e && e->len<=LOG_TEXT?log_format(e,klog_boot,line,sizeof(line)):0;
        crash_put(line,n);
    }
    crash_str("end\n");
    const char *why=crash_holding?"holding-previous-dump":!crash_ready?"no-crash-area":!crash_dev.write || !crash_dev.flush?"read-only":0;
    if(!why) {
        nvme_crash_fatal();
        clear(crash_head,sizeof(crash_head));
        bytes(crash_head,"EIDCRSH1",8);
        crash_le(crash_head+8,klog_boot,8); crash_le(crash_head+16,crash_used,8);
        crash_le(crash_head+24,gk_wall_ns(&boot_clock),8);
        crash_le(crash_head+32,efs_crc(crash_text,crash_used),4);
        crash_le(crash_head+4092,efs_crc(crash_head,4092),4);
        /* Text first, header last: a torn dump has no valid header. */
        for(uint64_t b=0;!why && b*EFS_BLOCK<crash_used;b++)
            if(!crash_dev.write(crash_dev.ctx,crash_base+1+b,crash_text+b*EFS_BLOCK)) why="write";
        if(!why && !crash_dev.flush(crash_dev.ctx)) why="flush";
        if(!why && !crash_dev.write(crash_dev.ctx,crash_base,crash_head)) why="write";
        if(!why && !crash_dev.flush(crash_dev.ctx)) why="flush";
    }
    /* Publish before touching slow or unavailable output devices. */
    serial_write("\n");
    serial_emit((const char *)crash_text,crash_used);
    if(why) { serial_write("EIDOLON_CRASH_NOT_SAVED reason="); serial_write(why); }
    else {
        serial_write("EIDOLON_CRASH_SAVED bytes="); serial_dec(crash_used,1);
        nvme_stats n;
        if(crash_queue && nvme_status(&n)) { serial_write(" controller_resets="); serial_dec(n.crash_resets,1); }
    }
    /* The save attempt has finished. Frame ownership is supplementary
       serial output, never a dependency of the on-disk report. */
    serial_write("\n");
    memory_command();
    serial_write("EIDOLON_CRASH rebooting\n");
    x86_out8(0xcf9,6);
    for(;;) __asm__ volatile("cli; hlt");
}
/* At boot: find the area, import a saved dump, then clear it. */
static void crash_boot(void) {
    uint64_t base=0,blocks=0;
    char path[32]="/system/crash/";
    if(efs_crash_area(&fs,&base,&blocks)) {
        KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
        serial_write("EIDOLON_CRASH area=none\n");
        KLOG_END();
        return;
    }
    crash_base=base; crash_dev=fs.dev;
    /* Prefer the dedicated queue pair: a fault inside the filesystem's own
       NVMe command cannot leave it half-used. */
    crash_queue=fs.dev.write && nvme_crash_device(&fs.dev,&crash_dev);
    crash_ready=crash_dev.write && crash_dev.flush;
    /* Gather the facts, then let the tested policy decide; only an
       imported or provably corrupt dump is ever erased. */
    crash_facts facts={0};
    uint64_t boot=0,size=0;
    facts.header_read=fs.dev.read(fs.dev.ctx,base,crash_head);
    if(facts.header_read) {
        facts.header_blank=!crash_get(crash_head,8) && !crash_get(crash_head+16,8);
        boot=crash_get(crash_head+8,8); size=crash_get(crash_head+16,8);
        facts.header_valid=crash_get(crash_head,8)==crash_get((const uint8_t *)"EIDCRSH1",8) &&
                           crash_get(crash_head+4092,4)==efs_crc(crash_head,4092) &&
                           size<=CRASH_TEXT;
    }
    if(facts.header_read && !facts.header_blank && facts.header_valid) {
        facts.payload_read=1;
        for(uint64_t b=0;facts.payload_read && b*EFS_BLOCK<size;b++)
            facts.payload_read=fs.dev.read(fs.dev.ctx,base+1+b,crash_text+b*EFS_BLOCK);
        facts.payload_valid=facts.payload_read &&
                            crash_get(crash_head+32,4)==efs_crc(crash_text,(size_t)size);
    }
    efs_rc rc=EFS_STATE;
    const char *why=0;
    if(facts.payload_valid) {
        static const char digits[]="0123456789abcdef";
        for(unsigned i=0;i<16;i++) path[14+i]=digits[(boot>>(60-4*i))&15];
        path[30]=0;
        if((why=maintenance_fenced())) {}
        else if((rc=efs_begin(&fs,"/"))) why="draft-unavailable";
        else {
            rc=efs_create(&fs,"/system",EFS_DIR);
            if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,"/system/crash",EFS_DIR);
            if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,path,EFS_FILE);
            if(!rc || rc==EFS_EXISTS) rc=efs_replace(&fs,path,crash_text,(size_t)size);
            if(!rc) rc=efs_commit(&fs,0,0);
            if(fs.editing) efs_discard(&fs);
            if(rc) why="not-published";
        }
        facts.imported=!why;
    }
    const enum crash_state state=crash_assess(&facts);
    const char *cleared="";
    if(crash_clear(state)) {
        /* Through the filesystem's own device: the crash device may reset
           the controller, which only the fatal path may do. */
        if(!fs.dev.write || !fs.dev.flush) cleared=" clear=read-only";
        else {
            clear(crash_head,sizeof(crash_head));
            cleared=fs.dev.write(fs.dev.ctx,base,crash_head) && fs.dev.flush(fs.dev.ctx)?
                    "":" clear=failed";
        }
    }
    if(state!=CRASH_EMPTY) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_CRASH_FOUND state="); serial_write(crash_state_name(state));
        if(facts.payload_valid) {
            serial_write(" boot="); serial_hex_width(boot,16);
            serial_write(" bytes="); serial_dec(size,1);
        }
        if(state==CRASH_IMPORTED) { serial_write(" path="); serial_write(path); }
        if(why) {
            serial_write(" reason="); serial_write(why);
            serial_write(" rc="); serial_hex_width((unsigned)rc,2);
            serial_write(" kept=yes");
        }
        serial_write(cleared);
        serial_write("\n");
        KLOG_END();
    }
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_CRASH area="); serial_dec(base,1);
    serial_write(" blocks="); serial_dec(blocks,1);
    /* A dump kept for the next boot is not overwritten by a new fault. */
    if(state==CRASH_IMPORT_REFUSED || state==CRASH_UNREADABLE) {
        crash_ready=0; crash_holding=1;
        serial_write(" state=holding-dump");
    } else serial_write(crash_ready?" state=ready":" state=read-only");
    serial_write(crash_queue?" path=nvme-queue2\n":" path=shared\n");
    KLOG_END();
}
static void crash_command(const char *cmd) {
    if(equals(cmd,"crash test")) {
        serial_write("crash test: faulting in the kernel\n");
        __asm__ volatile("ud2");
    }
    if(equals(cmd,"crash test nvme") || equals(cmd,"crash test nvme-reset")) {
        /* Fault inside the NVMe driver with a filesystem command in
           flight; nvme-reset also disables the controller first. */
        if(!nvme_fault_arm(&fs.dev,equals(cmd,"crash test nvme")?1:2)) {
            serial_write("crash test refused: writable NVMe required\n");
            return;
        }
        serial_write("crash test: faulting inside the NVMe driver\n");
        (void)fs.dev.flush(fs.dev.ctx);
        (void)nvme_fault_arm(&fs.dev,0);
        serial_write("crash test: the armed fault did not fire\n");
        return;
    }
    if(equals(cmd,"crash enable")) {
        efs_rc rc=EFS_OK;
        const char *why=maintenance_fenced();
        if(!why && (rc=efs_begin(&fs,"/"))) why="draft-unavailable";
        if(!why) {
            rc=efs_crash_enable(&fs);
            if(!rc) rc=efs_commit(&fs,0,0);
            if(fs.editing) efs_discard(&fs);
            if(rc) why=rc==EFS_LIMIT?"area-in-use":"not-published";
        }
        KLOG_BEGIN(LOG_STORAGE,why?LOG_WARN:LOG_INFO);
        if(why) {
            serial_write("EIDOLON_CRASH_AREA_REFUSED "); serial_write(why);
            serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        } else {
            serial_write("EIDOLON_CRASH_AREA_ENABLED generation=");
            serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        }
        KLOG_END();
        if(!why) crash_boot();
        return;
    }
    uint64_t base,blocks;
    if(efs_crash_area(&fs,&base,&blocks)) { serial_write("crash area=none (crash enable)\n"); return; }
    serial_write("crash area="); serial_dec(base,1); serial_write(" blocks="); serial_dec(blocks,1);
    serial_write(crash_ready?" state=ready":" state=read-only");
    serial_write(crash_queue?" path=nvme-queue2\n":" path=shared\n");
}
static void storage_command(void) {
    nvme_stats n;
    if(!nvme_status(&n)) { serial_write("storage nvme=none\n"); return; }
    serial_write("storage completions="); serial_write(n.irq?"msix":"polled");
    serial_write(n.msix?" msix=yes":" msix=no");
    serial_write(" irq_completions="); serial_dec(n.irq_completions,1);
    serial_write(" polled_completions="); serial_dec(n.polled_completions,1);
    serial_write(" irq_waits="); serial_dec(n.irq_waits,1);
    serial_write(" nvme_wakes="); serial_dec(gu_irq_counts[3],1);
    serial_write(" nvme_interrupts="); serial_dec(gu_irq_counts[3]+irq_exits[3],1);
    serial_write(n.crash_queue?" crash_queue=2\n":" crash_queue=none\n");
}
static void interrupts_command(void) {
    serial_write("interrupts keyboard=");
    serial_write(irq_keyboard_routed?"irq":console_state()->keyboard==CK_READY?"polled":"none");
    serial_write(irq_serial_routed?" serial=irq":" serial=polled");
    serial_write(irq_idle?" idle=hlt":" idle=poll");
    serial_write(" wake_keyboard="); serial_dec(gu_irq_counts[1],1);
    serial_write(" wake_serial="); serial_dec(gu_irq_counts[2],1);
    serial_write(" exit_keyboard="); serial_dec(irq_exits[1],1);
    serial_write(" exit_serial="); serial_dec(irq_exits[2],1);
    serial_write(" wake_nvme="); serial_dec(gu_irq_counts[3],1);
    serial_write(" wake_hpet="); serial_dec(gu_irq_counts[4],1);
    serial_write(hpet_ready?" hpet=routed":" hpet=none");
    serial_write("\n");
}
static void console_boot(void) {
    console_init(eidolon_boot_handoff);
    const unsigned usb=console_usb_init(outside_ram);
    const console_status *c=console_state();
    /* Lines printed before the screen existed are already in the log. */
    for(uint64_t seq=log_first(&klog);seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        for(unsigned i=0;e && i<e->len;i++) console_feed((uint8_t)e->text[i]);
        console_feed('\r'); console_feed('\n');
    }
    KLOG_BEGIN(LOG_DISPLAY,c->display==CD_REFUSED?LOG_WARN:LOG_INFO);
    serial_write("EIDOLON_DISPLAY ");
    if(c->display==CD_READY) {
        serial_write("console cols="); serial_dec(c->cols,1);
        serial_write(" rows="); serial_dec(c->rows,1);
        serial_write(" mode="); serial_dec(c->width,1); serial_write("x"); serial_dec(c->height,1);
        serial_write(c->cache==FB_WC?" cache=wc":c->cache==FB_UC_MINUS?" cache=uc-":" cache=uc");
    } else if(c->display==CD_REFUSED) {
        serial_write("refused mode="); serial_dec(c->width,1); serial_write("x"); serial_dec(c->height,1);
    } else serial_write("none");
    serial_write("\n");
    KLOG_END();
    KLOG_BEGIN(LOG_KEYBOARD,c->keyboard==CK_REFUSED?LOG_WARN:LOG_INFO);
    serial_write("EIDOLON_KEYBOARD ");
    serial_write(c->keyboard==CK_READY?"ps2 ready layout=":c->keyboard==CK_REFUSED?"ps2 refused":
                 c->keyboard==CK_NOT_ADVERTISED?"ps2 not-advertised":"ps2 not-probed");
    if(c->keyboard==CK_READY) serial_write(kbd_layout_name(console_layout()));
    serial_write("\n");
    KLOG_END();
    if(usb!=USB_KEY_NONE) {
        KLOG_BEGIN(LOG_KEYBOARD,usb==USB_KEY_READY?LOG_INFO:LOG_WARN);
        serial_write(usb==USB_KEY_READY?"EIDOLON_USB_KEYBOARD ready transport=poll\n":
                     usb==USB_KEY_QUARANTINED?"EIDOLON_USB_KEYBOARD quarantined\n":"EIDOLON_USB_KEYBOARD refused\n");
        KLOG_END();
    }
}
static void native_time_boot(void) {
    clk_init(&boot_clock,eidolon_rtc_century);
    log_init(&klog,gk_mono,gk_wall_ns,&boot_clock);
    log_set_sink(&klog,gk_sink,0);
    serial_capture=gk_capture;
    serial_mirror=gk_mirror;
    KLOG_BEGIN(LOG_CLOCK,boot_clock.calibrated?LOG_INFO:LOG_WARN);
    serial_write("EIDOLON_CLOCK tsc_hz=");
    if(boot_clock.calibrated) serial_dec(boot_clock.hz,1);
    else serial_write("unavailable");
    serial_write(" invariant_tsc="); serial_write(boot_clock.invariant?"1":"0");
    serial_write(" century=");
    serial_write(boot_clock.century==CLK_CENTURY_RTC?"rtc":"assumed");
    serial_write(" century_register=");
    if(boot_clock.century_register) { serial_write("0x"); serial_hex_width(boot_clock.century_register,2); }
    else serial_write(eidolon_rtc_century<0?"no-fadt":"none");
    time_report(" wall=");
    KLOG_END();
    (void)ent_detect(&boot_entropy);
    KLOG_BEGIN(LOG_ENTROPY,boot_entropy.status==ENT_OK?LOG_INFO:LOG_WARN);
    entropy_report("EIDOLON_ENTROPY ");
    serial_write("\n");
    KLOG_END();
    /* A boot identifier ties persisted log lines to one boot. */
    uint8_t id[8];
    if(ent_fill(&boot_entropy,id,sizeof(id))==ENT_OK)
        for(unsigned i=0;i<sizeof(id);i++) klog_boot=klog_boot<<8|id[i];
    else klog_boot=gk_tsc()^((uint64_t)gk_wall_ns(&boot_clock)<<1);
    KLOG_BEGIN(LOG_LOG,LOG_INFO);
    serial_write("EIDOLON_LOG ring entries="); serial_dec(LOG_ENTRIES,1);
    serial_write(" boot="); serial_hex_width(klog_boot,16); serial_write("\n");
    KLOG_END();
    console_boot();
}
static void entropy_command(void) {
    uint8_t sample[16];
    entropy_report("entropy ");
    if(ent_fill(&boot_entropy,sample,sizeof(sample))==ENT_OK) {
        serial_write(" sample=");
        for(unsigned i=0;i<sizeof(sample);i++) serial_hex_width(sample[i],2);
    } else {
        serial_write(" sample=refused reason="); serial_write(ent_status_name(boot_entropy.status==ENT_OK?ENT_UNAVAILABLE:boot_entropy.status));
    }
    serial_write("\n");
}
static void oid_write(const efs_oid *id) {
    for(unsigned i=0;i<sizeof(id->bytes);i++) serial_hex_width(id->bytes[i],2);
}
/* Trusted controller maintenance, fenced like package publication. The
   volume becomes incompatible with readers that predate random IDs. */
static void namespace_enable(void) {
    efs_oid root;
    const char *why=0;
    efs_rc rc=EFS_OK;
    if(worker_draft_pending(&worker_sandbox)) why="worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    else if(!b_service_fs_ready()) why="storage-unavailable";
#endif
    else if(efs_identity(&fs,0,0,"/",&root)==EFS_OK) {
        serial_write("EIDOLON_NAMESPACE_ENABLED already root="); oid_write(&root);
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        return;
    }
    else if((rc=efs_begin(&fs,"/"))!=EFS_OK) why="draft-unavailable";
    else if((rc=efs_namespace_enable(&fs))!=EFS_OK) {
        efs_discard(&fs);
        why=rc==EFS_UNSUPPORTED?"no-entropy-source":"entropy-failed";
    } else if((rc=efs_commit(&fs,0,0))!=EFS_OK) {
        if(fs.editing) efs_discard(&fs);
        why="not-published";
    }
    if(why) {
        serial_write("EIDOLON_NAMESPACE_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    (void)efs_identity(&fs,0,0,"/",&root);
    serial_write("EIDOLON_NAMESPACE_ENABLED mode=random128 root="); oid_write(&root);
    serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
}
/* Trusted controller maintenance, fenced like namespace enable. Older
   builds refuse the volume afterwards. */
static void timestamps_enable(void) {
    const char *why=0;
    efs_rc rc=EFS_OK;
    uint64_t published=0;
    if(worker_draft_pending(&worker_sandbox)) why="worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    else if(!b_service_fs_ready()) why="storage-unavailable";
#endif
    else if(efs_published(&fs,0,&published)==EFS_OK) {
        serial_write("EIDOLON_TIMESTAMPS_ENABLED already generation=");
        serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        return;
    }
    else if((rc=efs_begin(&fs,"/"))!=EFS_OK) why="draft-unavailable";
    else if((rc=efs_times_enable(&fs))!=EFS_OK) {
        efs_discard(&fs);
        why=rc==EFS_UNSUPPORTED?"no-wall-clock":"refused";
    } else if((rc=efs_commit(&fs,0,0))!=EFS_OK) {
        if(fs.editing) efs_discard(&fs);
        why="not-published";
    }
    if(why) {
        serial_write("EIDOLON_TIMESTAMPS_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    (void)efs_published(&fs,0,&published);
    serial_write("EIDOLON_TIMESTAMPS_ENABLED generation="); serial_hex_width(efs_generation(&fs),4);
    serial_write(" published="); serial_utc((int64_t)(published/UINT64_C(1000000000)));
    serial_write("\n");
}
static void stamp_write(const char *label,uint64_t ns) {
    serial_write(label);
    if(ns) serial_utc((int64_t)(ns/UINT64_C(1000000000)));
    else serial_write("unknown");
}
static void list_command(const char *path,unsigned ids) {
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,path,&info);
    if(!rc && info.kind!=EFS_DIR) rc=EFS_KIND;
    serial_write(ids?"ls --ids ":"ls "); serial_write(path);
    if(rc) {
        serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    serial_write("\n");
    size_t n=1;
    while(path[n]) ++n;
    unsigned count=0;
    for(unsigned i=0;;i++) {
        efs_entry_info entry;
        if(!efs_entry(&fs,0,i,&entry)) break;
        if(!prefix(entry.path,path) || (n>1 && entry.path[n]!='/')) continue;
        const char *name=entry.path+n+(n>1);
        const char *end=name;
        while(*end && *end!='/') ++end;
        if(*end || end==name) continue;
        serial_write(entry.kind==EFS_DIR?"directory ":"file ");
        serial_dec(entry.kind==EFS_DIR?0:entry.size,1);
        serial_write(" "); serial_write(name);
        if(ids) {
            efs_oid oid;
            serial_write(" id=");
            /* Only a volume without random identities has none to show;
               any other failure is a refusal, not a missing feature. */
            const efs_rc id_rc=efs_identity(&fs,0,0,entry.path,&oid);
            if(id_rc==EFS_OK) oid_write(&oid);
            else if(id_rc==EFS_UNSUPPORTED) serial_write("unavailable");
            else { serial_write("refused rc="); serial_hex_width((unsigned)id_rc,2); }
        }
        serial_write("\n");
        ++count;
    }
    serial_write("entries="); serial_dec(count,1); serial_write("\n");
}
static int find_name_valid(const char *name) {
    for(unsigned i=0;i<EFS_PATH-1;i++) {
        const unsigned c=(unsigned char)name[i];
        if(!c) return i && !equals(name,".") && !equals(name,"..");
        if(c<33 || c>126 || c=='/' || c=='\\') return 0;
    }
    return 0;
}
static void find_command(const char *name) {
    if(!find_name_valid(name)) {
        serial_write("usage: find NAME (one exact basename)\n");
        return;
    }
    /* Refuse in the same form as ls, with the filesystem's reason. */
    efs_info root;
    efs_rc rc=efs_stat(&fs,0,0,"/",&root);
    if(!rc && !efs_generation(&fs)) rc=EFS_STATE;
    if(rc) {
        serial_write("find "); serial_write(name);
        serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    serial_write("find "); serial_write(name); serial_write("\n");
    unsigned matches=0;
    for(unsigned i=0;;i++) {
        efs_entry_info entry;
        if(!efs_entry(&fs,0,i,&entry)) break;
        const char *leaf=entry.path;
        for(const char *p=entry.path;*p;p++) if(*p=='/') leaf=p+1;
        if(!equals(leaf,name)) continue;
        serial_write(entry.kind==EFS_DIR?"directory ":"file ");
        serial_write(entry.path); serial_write("\n");
        ++matches;
    }
    serial_write("matches="); serial_dec(matches,1); serial_write("\n");
}
static void stat_command(const char *path) {
    efs_info info;
    const efs_rc rc=efs_stat(&fs,0,0,path,&info);
    serial_write("stat "); serial_write(path);
    if(rc) { serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); return; }
    serial_write(info.kind==EFS_DIR?" kind=directory":" kind=file");
    serial_write(" size="); serial_dec(info.size,1);
    if(!info.timed) { serial_write(" times=off\n"); return; }
    if(path[0]=='/' && !path[1]) {
        uint64_t published=0;
        (void)efs_published(&fs,0,&published);
        stamp_write(" published=",published);
    } else {
        stamp_write(" created=",info.created);
        stamp_write(" modified=",info.modified);
    }
    serial_write("\n");
}
/* This is a controller command, not a worker IPC operation. Retain one
   committed file view for both reads; never expose or run its contents. */
static int elf_check_read(void *ctx,uint64_t pos,void *out,size_t n) {
    const uint64_t lease=*(const uint64_t *)ctx;
    size_t got=0;
    return efs_lease_read(&fs,lease,pos,out,n,&got)==EFS_OK && got==n;
}
static void elf_check_command(const char *path) {
    if(!prefix(path,"/work/")) {
        serial_write("EIDOLON_ELF_REFUSED reason=path-outside-work\n");
        return;
    }
    uint64_t lease=0;
    efs_info file;
    const efs_rc rc=efs_lease_open(&fs,path,&lease,&file);
    if(rc) {
        serial_write("EIDOLON_ELF_REFUSED reason=file-unavailable rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    gu_static_elf_info result;
    const int oversize=file.size>GU_RT_STATIC_ELF_FILE_MAX;
    const gu_elf_check checked=oversize?GU_ELF_INVALID:
        gu_rt_inspect_static_read(elf_check_read,&lease,(size_t)file.size,&result);
    if(efs_lease_close(&fs,lease)!=EFS_OK || checked==GU_ELF_IO) {
        serial_write("EIDOLON_ELF_REFUSED reason=storage-error\n");
        return;
    }
    if(checked!=GU_ELF_OK) {
        serial_write(oversize?"EIDOLON_ELF_REFUSED reason=file-too-large\n":
                              "EIDOLON_ELF_REFUSED reason=unsupported-layout\n");
        return;
    }
    serial_write("EIDOLON_ELF_LAYOUT entry="); serial_hex(result.entry);
    serial_write(" phdr="); serial_hex(result.phdr);
    serial_write(" loads="); serial_dec(result.load_segments,1);
    serial_write(" pages="); serial_dec(result.mapped_pages,1);
    serial_write(" executed=no\n");
}
#ifdef EIDOLON_LAUNCH_RESIDENT
#if EIDOLON_LAUNCH_TEST
static int launch_fixture_rebind;
static void launch_rebind(const char *path) {
    static const char other[]="#!/not-an-elf\n";
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=efs_replace(&fs,path,other,sizeof(other)-1);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    serial_write(rc?"EIDOLON_LAUNCH_FIXTURE rebind-refused\n":
                    "EIDOLON_LAUNCH_FIXTURE rebound\n");
}
#endif
static void launch_refused(const char *reason) {
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_LAUNCH_REFUSED reason="); serial_write(reason); serial_write("\n");
    KLOG_END();
}
static int launch_is(const char *s,unsigned n,const char *word) {
    unsigned i=0;
    while(i<n && word[i] && s[i]==word[i]) ++i;
    return i==n && !word[i];
}
static int launch_same_target(const efs_target *a,const efs_target *b) {
    for(unsigned i=0;i<16;i++)
        if(a->volume[i]!=b->volume[i] || a->lineage[i]!=b->lineage[i] ||
           a->root.bytes[i]!=b->root.bytes[i] || a->object.bytes[i]!=b->object.bytes[i]) return 0;
    return 1;
}
typedef struct { uint64_t generation; efs_target target; } launch_pin;
static int launch_changed(const launch_pin *pin,const char *path) {
    efs_target now;
    if(efs_generation(&fs)!=pin->generation) return 1;
    if(efs_target_file(&fs,path,&now)!=EFS_OK) return 1;
    return !launch_same_target(&pin->target,&now);
}
static const char *launch_end_name(const char *why) {
    if(!why) return "exit";
    if(equals(why,"timer") || equals(why,"timeout")) return "timeout";
    if(equals(why,"core-offline") || equals(why,"ended-by-console") || equals(why,"out-of-memory") || equals(why,"runtime-image") ||
       equals(why,"storage-error") || equals(why,"exit-status")) return why;
    return "fault";
}
static int launch_decimal(const char *s,unsigned n,uint64_t *out) {
    uint64_t v=0;
    if(!n) return 0;
    for(unsigned i=0;i<n;i++) {
        if(s[i]<'0' || s[i]>'9') return 0;
        if(v>(UINT64_MAX-(unsigned)(s[i]-'0'))/10) return 0;
        v=v*10+(unsigned)(s[i]-'0');
    }
    *out=v;
    return 1;
}
static void launch_report(gu_sandbox *sandbox,uint64_t generation) {
    const char *name=launch_end_name(sandbox->launch.reason);
    launch_receipt *r=&launch_receipts[launch_serial%GU_LAUNCH_RECEIPTS];
    r->serial=++launch_serial;
    r->status=sandbox->launch.status;
    r->generation=(unsigned)generation;
    r->reason=name;
    r->maps_denied=sandbox->launch.maps_denied;
    KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
    serial_write("EIDOLON_LAUNCH_END status="); serial_dec(sandbox->launch.status,1);
    serial_write(" reason="); serial_write(name);
    if(sandbox->launch.reason && equals(name,"fault")) {
        serial_write(" detail="); serial_write(sandbox->launch.reason);
    }
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.local_calls) {
        serial_write(" ap-local-calls="); serial_dec(sandbox->launch.local_calls,1);
    }
    if(sandbox->launch.bsp_overlap) serial_write(" bsp-ap-overlap=1");
    if(__atomic_load_n(&sandbox->launch.parallel,__ATOMIC_ACQUIRE)) serial_write(" parallel-threads=1");
    if(sandbox->launch.cores_used) {
        serial_write(" ap-mask="); serial_hex_width(sandbox->launch.cores_used,sandbox->launch.cores_used>255?4:2);
        if(sandbox->launch.ap_ticks) { serial_write(" ap-ticks="); serial_dec(sandbox->launch.ap_ticks,1); }
        if(sandbox->launch.borrowed_slices) {
            serial_write(" borrowed="); serial_dec(sandbox->launch.borrowed_slices,1);
        }
    }
#endif
    if(sandbox->launch.maps_denied) {
        serial_write(" maps-denied="); serial_dec(sandbox->launch.maps_denied,1);
    }
    serial_write(" generation="); serial_hex_width(generation,4);
    serial_write(" receipt="); serial_dec(r->serial,1);
    serial_write("\n");
    KLOG_END();
}
static void launch_receipts_command(void) {
    if(!launch_serial) { serial_write("EIDOLON_LAUNCH_RECEIPTS none\n"); return; }
    const uint64_t first=launch_serial>GU_LAUNCH_RECEIPTS?launch_serial-GU_LAUNCH_RECEIPTS+1:1;
    for(uint64_t n=first;n<=launch_serial;n++) {
        const launch_receipt *r=&launch_receipts[(n-1)%GU_LAUNCH_RECEIPTS];
        serial_write("EIDOLON_LAUNCH_RECEIPT serial="); serial_dec(r->serial,1);
        serial_write(" status="); serial_dec(r->status,1);
        serial_write(" reason="); serial_write(r->reason);
        if(r->maps_denied) {
            serial_write(" maps-denied="); serial_dec(r->maps_denied,1);
        }
        serial_write(" generation="); serial_hex_width(r->generation,4);
        serial_write("\n");
    }
}
static void launch_usage(void) {
#ifdef EIDOLON_MODEL_LINK
    serial_write("usage: run [--grant LIST] [--time MS] [--memory BYTES] [--model-wait SECONDS] /work/PATH [ARG...]\n");
#else
    serial_write("usage: run [--grant LIST] [--time MS] [--memory BYTES] /work/PATH [ARG...]\n");
#endif
}
static int launch_release_files(gu_sandbox *sandbox) {
    int ok=1;
    while(sandbox->launch.nfiles) {
        const unsigned i=--sandbox->launch.nfiles;
        if(sandbox->launch.files[i].lease && efs_lease_close(&fs,sandbox->launch.files[i].lease)!=EFS_OK) ok=0;
        sandbox->launch.files[i].lease=0;
        sandbox->launch.files[i].handle=0;
        sandbox->launch.files[i].origin=0;
    }
    return ok;
}
static void launch_caps(launch_state *l) {
    static const uint64_t order[]={GU_CAP_CONSOLE,GU_CAP_INPUT,GU_CAP_CLOCK,GU_CAP_RANDOM,GU_CAP_SPAWN,GU_CAP_THREADS
#ifdef EIDOLON_MODEL_LINK
        ,GU_CAP_MODEL
#endif
    };
    l->ncaps=0;
    for(unsigned i=0;i<sizeof(order)/sizeof(order[0]);i++)
        if(l->granted&order[i]) l->caps[l->ncaps++]=(gu_cap){order[i],0};
    for(unsigned i=0;i<l->nfiles;i++)
        l->caps[l->ncaps++]=(gu_cap){GU_CAP_FILE_READ,l->files[i].handle};
    if(l->dir.handle) l->caps[l->ncaps++]=(gu_cap){GU_CAP_DIR_READ,l->dir.handle};
    if(l->write.handle) l->caps[l->ncaps++]=(gu_cap){GU_CAP_FILE_WRITE,l->write.handle};
}
enum { CHILD_FREE, CHILD_LIVE, CHILD_ENDED, CHILD_QUARANTINED };
typedef struct {
    gu_sandbox sandbox;
    gu_thread thread;
    gu_sandbox *parent;
    uint64_t handle;
    gu_child_status result;
    unsigned state;
} process_child;
static process_child process_children[PROCESS_CHILDREN];
static uint64_t process_serial;
typedef struct { gu_thread thread; gu_mail liaison; gu_sandbox *sandbox; } process_thread;
static process_thread process_threads[(PROCESS_CHILDREN+DETACHED_ROOTS+1)*GU_EXTRA_THREADS];
static uint64_t thread_serial;
static process_thread *process_find_thread(const gu_sandbox *sandbox,unsigned index) {
    for(unsigned i=0;i<sizeof(process_threads)/sizeof(*process_threads);i++)
        if(process_threads[i].sandbox==sandbox && process_threads[i].thread.mail_index==index)
            return &process_threads[i];
    return 0;
}
static uint64_t process_thread_start(gu_sandbox *sandbox,const struct frame *regs) {
    if(thread_serial==UINT64_MAX ||
       !gu_rt_span(&sandbox->address_space,regs->rdi,1,GU_PERM_EXEC) ||
       !gu_rt_span(&sandbox->address_space,regs->rdx,1,GU_PERM_EXEC)) return 0;
    unsigned slot=0;
    while(slot<GU_EXTRA_THREADS && process_find_thread(sandbox,slot+1)) ++slot;
    if(slot==GU_EXTRA_THREADS) return 0;
    unsigned i=0;
    while(i<sizeof(process_threads)/sizeof(*process_threads) && process_threads[i].sandbox) ++i;
    if(i==sizeof(process_threads)/sizeof(*process_threads)) return 0;
    /* A thread's stack and mailbox count against the launch's memory
       budget, as mapped pages do. The frame account also holds the
       launch's page tables, so it is not the limit. */
    unsigned live=0, peak=0;
    uint32_t touched=0;
    gu_rt_backing_stats(&sandbox->address_space,&live,&peak,&touched);
    const uint64_t used=(uint64_t)(live+gu_rt_thread_frames(&sandbox->address_space))*PAGE,
                   need=(uint64_t)(GU_THREAD_MAIL_PAGES+GU_THREAD_STACK_PAGES)*PAGE;
    if(used>sandbox->launch.memory_bytes || need>sandbox->launch.memory_bytes-used) return 0;
    const uint64_t top=gu_rt_thread_create(&sandbox->address_space,slot);
    if(!top) return 0;
    process_thread *entry=&process_threads[i];
    clear(entry,sizeof(*entry));
    gu_thread *t=&entry->thread;
    t->mail_snapshot=&entry->liaison;
    t->mail_index=slot+1;
    t->fx[0]=0x7f; t->fx[1]=3; t->fx[24]=0x80; t->fx[25]=0x1f;
    t->regs.rip=regs->rdi;
    t->regs.rdi=regs->rsi;
    t->regs.rsi=regs->rdx;
    t->regs.rsp=top-8;
    t->regs.cs=0x23; t->regs.ss=0x1b; t->regs.flags=0x202;
    entry->sandbox=sandbox;
    return ++thread_serial;
}
static void process_end_thread(gu_sandbox *sandbox,unsigned index) {
    process_thread *t=process_find_thread(sandbox,index);
    if(!t) eidolon_park();
    gu_rt_thread_release(&sandbox->address_space,index-1);
    clear(t,sizeof(*t));
}
static void process_drop_threads(gu_sandbox *sandbox) {
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.stranded) return;
#endif
    for(unsigned i=1;i<=GU_EXTRA_THREADS;i++)
        if(process_find_thread(sandbox,i)) process_end_thread(sandbox,i);
}

#ifdef EIDOLON_AP_EXEC
static unsigned pool_affinity(const gu_sandbox *sandbox,int *lendable) {
    unsigned allowed=UINT32_MAX;
    const gu_sandbox *toward=0;
    for(const gu_sandbox *s=sandbox;s;toward=s,s=s->launch.parent) {
        if(s->launch.carved) {
            allowed&=s->launch.carved;
            *lendable=0;
        }
        for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
            const process_child *c=&process_children[i];
            if(c->state==CHILD_LIVE && c->parent==s && &c->sandbox!=toward && c->sandbox.launch.carved) {
                allowed&=~c->sandbox.launch.carved;
                *lendable=0;
            }
        }
    }
    return allowed;
}
static unsigned pool_carves(unsigned id,const gu_sandbox *root) {
    unsigned mask=0;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && (!root || c->sandbox.launch.root==root) &&
           worker_pool(&c->sandbox)==id)
            mask|=c->sandbox.launch.carved;
    }
    return mask;
}
static gu_sandbox *pool_quota_owner(gu_sandbox *s) {
    while(s->launch.parent && !s->launch.quota_share) s=s->launch.parent;
    return s;
}
static unsigned pool_quota_children(const gu_sandbox *parent,uint64_t epoch) {
    unsigned quota=0;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && c->parent==parent && c->sandbox.launch.quota_start<=epoch)
            quota+=c->sandbox.launch.quota_share;
    }
    return quota;
}
static unsigned pool_quota_capacity(gu_sandbox *account,unsigned pool,uint64_t epoch) {
    const launch_state *l=&account->launch;
    if(epoch<l->quota_start) return 0;
    const unsigned assigned=l->quota_share?l->quota_share:core_pools.pools[pool].quota;
    const unsigned children=pool_quota_children(account,epoch);
    return children<assigned?(assigned-children)*(CP_PERIOD_TICKS/CP_MILLI):0;
}
static int pool_has_quota_carve(unsigned id,const gu_sandbox *root) {
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && c->sandbox.launch.quota_share &&
           (!root || c->sandbox.launch.root==root) && worker_pool(&c->sandbox)==id)
            return 1;
    }
    return 0;
}
#endif
static process_child *process_find(const gu_sandbox *parent,uint64_t handle) {
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        process_child *c=&process_children[i];
        if(c->state!=CHILD_FREE && c->parent==parent && c->handle==handle) return c;
    }
    return 0;
}
static int process_has_peers(const gu_sandbox *sandbox) {
    if(sandbox!=&worker_sandbox) return 1;
    for(unsigned i=1;i<=GU_EXTRA_THREADS;i++) if(process_find_thread(sandbox,i)) return 1;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) if(process_children[i].state==CHILD_LIVE) return 1;
    return 0;
}
static int process_has_live_child(const gu_sandbox *sandbox) {
    for(unsigned i=0;i<PROCESS_CHILDREN;i++)
        if(process_children[i].state==CHILD_LIVE && process_children[i].parent==sandbox) return 1;
    return 0;
}
static uint64_t process_file(const launch_state *l,uint64_t handle) {
    if(!handle) return 0;
    for(unsigned i=0;i<l->nfiles;i++) if(l->files[i].handle==handle) return l->files[i].lease;
    return 0;
}
/* The directory a file was opened through travels with the file, so
   revoking the directory reaches copies passed on in the tree even after
   the opener closed its own handle. */
static uint64_t process_file_origin(const launch_state *l,uint64_t handle) {
    for(unsigned i=0;handle && i<l->nfiles;i++) if(l->files[i].handle==handle) return l->files[i].origin;
    return 0;
}
static void process_finish(process_child *,uint64_t);
static void process_drop_children(gu_sandbox *sandbox) {
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        process_child *c=&process_children[i];
        if(c->state==CHILD_FREE || c->parent!=sandbox) continue;
        if(c->state==CHILD_LIVE) process_finish(c,GU_CHILD_ENDED);
#ifdef EIDOLON_AP_EXEC
        c->state=c->sandbox.launch.retain_frames?CHILD_QUARANTINED:CHILD_FREE;
#else
        c->state=CHILD_FREE;
#endif
        c->parent=0;
        c->handle=0;
    }
}
static uint64_t process_reason(const char *why) {
    if(!why) return GU_CHILD_EXIT;
    if(equals(why,"timeout") || equals(why,"timer")) return GU_CHILD_TIMEOUT;
    if(equals(why,"out-of-memory")) return GU_CHILD_OOM;
    return GU_CHILD_FAULT;
}
static void process_finish(process_child *c,uint64_t outcome) {
    gu_sandbox *sandbox=&c->sandbox;
    launch_state *l=&sandbox->launch;
#ifdef EIDOLON_AP_EXEC
    worker_ap_quiesce(sandbox,1);
    if(sandbox->launch.stranded) outcome=GU_CHILD_FAULT;
#endif
    process_drop_children(sandbox);
    process_drop_threads(sandbox);
    worker_line_end(sandbox);
    sandbox_discard(sandbox);
    worker_release(sandbox,0);
#ifdef EIDOLON_AP_EXEC
    if(l->quota_share && l->quota_epoch==clk_monotonic_ns(&boot_clock)/CP_PERIOD_NS) {
        launch_state *parent=&c->parent->launch;
        if(parent->quota_epoch!=l->quota_epoch) { parent->quota_epoch=l->quota_epoch; parent->quota_used=0; }
        parent->quota_used+=l->quota_used;
    }
#endif
    const int file_ok=launch_release_files(sandbox);
    const int exec_ok=efs_lease_close(&fs,l->exec_lease)==EFS_OK;
    if((!file_ok || !exec_ok) && outcome==GU_CHILD_EXIT) outcome=GU_CHILD_FAULT;
    c->parent->launch.cpu_left_ns+=l->cpu_left_ns;
    c->result=(gu_child_status){c->handle,outcome,l->status};
#ifdef EIDOLON_AP_EXEC
    if(!l->retain_frames)
#endif
        clear(l,sizeof(*l));
    c->state=CHILD_ENDED;
}
static uint64_t process_spawn(gu_sandbox *parent,const gu_spawn_request *request) {
    launch_state *p=&parent->launch;
    const uint64_t caps=GU_CAP_CONSOLE|GU_CAP_INPUT|GU_CAP_CLOCK|GU_CAP_RANDOM|GU_CAP_SPAWN|GU_CAP_THREADS;
    if(!(p->granted&GU_CAP_SPAWN) || request->capabilities&~(caps&p->granted) ||
       !request->time_ms || request->time_ms>GU_LAUNCH_TIME_MAX_MS ||
       request->memory_bytes%PAGE || request->memory_bytes>GU_LAUNCH_MEMORY_MAX ||
       request->weight>1024 || process_serial==UINT64_MAX) return 0;
#ifdef EIDOLON_AP_EXEC
    const unsigned own_pool=worker_pool(parent);
    if(request->quota_subset) {
        if(request->dedicated_subset || !own_pool || core_pools.pools[own_pool].kind!=CP_QUOTA ||
           pool_quota_owner(parent)!=parent || pool_other_holder(own_pool,p->root) || request->time_ms<=100)
            return 0;
        unsigned capacity=p->quota_share;
        if(!capacity) {
            const cp_pool *pool=&core_pools.pools[own_pool];
            capacity=pool->quota<pool->next_quota?pool->quota:pool->next_quota;
        }
        const unsigned lent=pool_quota_children(parent,UINT64_MAX);
        if(lent>=capacity || request->quota_subset>=capacity-lent) return 0;
    }
    if(request->dedicated_subset) {
        const unsigned pool=own_pool;
        int lendable=0;
        if(!pool || request->dedicated_subset>UINT32_MAX || pool_other_holder(pool,p->root) ||
           core_pools.pools[pool].kind!=CP_DEDICATED) return 0;
        const unsigned available=core_pools.pools[pool].mask&pool_affinity(parent,&lendable);
        if((request->dedicated_subset&~available) || request->dedicated_subset==available) return 0;
    }
#else
    if(request->dedicated_subset || request->weight || request->quota_subset) return 0;
#endif
    const uint64_t cpu=request->time_ms*UINT64_C(1000000);
    if(cpu>p->cpu_left_ns) return 0;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    if(now>=p->deadline_ns || cpu>p->deadline_ns-now) return 0;
    const uint64_t executable=process_file(p,request->executable);
    efs_info info;
    if(!executable || efs_lease_stat(&fs,executable,&info)!=EFS_OK ||
       info.size>GU_RT_STATIC_ELF_FILE_MAX) return 0;
    uint64_t files[GU_LAUNCH_FILES_MAX]={0}, origins[GU_LAUNCH_FILES_MAX]={0};
    for(unsigned i=0;i<GU_LAUNCH_FILES_MAX;i++) {
        if(!request->files[i]) continue;
        files[i]=process_file(p,request->files[i]);
        origins[i]=process_file_origin(p,request->files[i]);
        if(!files[i]) return 0;
        for(unsigned j=0;j<i;j++) if(request->files[j]==request->files[i]) return 0;
    }
    unsigned used_children=0;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++)
        if((process_children[i].state==CHILD_LIVE || process_children[i].state==CHILD_ENDED) &&
           process_children[i].parent && process_children[i].parent->launch.root==p->root)
            ++used_children;
    if(used_children>=PROCESS_TREE_CHILDREN) return 0;
    unsigned at=0;
    while(at<PROCESS_CHILDREN && process_children[at].state!=CHILD_FREE) ++at;
    if(at==PROCESS_CHILDREN || efs_lease_retain(&fs,executable)!=EFS_OK) return 0;
    process_child *c=&process_children[at];
    launch_state *l=&c->sandbox.launch;
    clear(l,sizeof(*l));
    l->exec_lease=executable;
    for(unsigned i=0;i<GU_LAUNCH_FILES_MAX;i++) if(files[i]) {
        if(efs_lease_retain(&fs,files[i])!=EFS_OK) goto refuse;
        l->files[l->nfiles].lease=files[i];
        l->files[l->nfiles].handle=l->nfiles+1;
        l->files[l->nfiles].origin=origins[i];
        ++l->nfiles;
    }
    l->next_handle=l->nfiles;
    static const char *const child_argv[]={"<child>"};
    l->read=elf_check_read;
    l->ctx=&l->exec_lease;
    l->size=(size_t)info.size;
    l->args=child_argv;
    l->argc=1;
    l->time_ms=request->time_ms;
    l->memory_bytes=request->memory_bytes;
    l->deadline_ns=now+cpu;
    l->cpu_left_ns=cpu;
    l->frame_parent=gu_rt_backing_owner(&parent->address_space);
    l->granted=request->capabilities|(l->nfiles?GU_CAP_FILE_READ:0);
    l->active=l->managed=1;
    l->root=p->root;
#ifdef EIDOLON_AP_EXEC
    l->ap_slot=l->child_ap=p->child_ap;
    l->detached=p->detached;
    l->weight=request->weight?(unsigned)request->weight:1;
    l->virtual_time=p->virtual_time;
    l->parent=parent;
    l->carved=(unsigned)request->dedicated_subset;
    l->quota_share=(unsigned)request->quota_subset;
    if(l->quota_share) l->quota_start=now/CP_PERIOD_NS+1;
#endif
    launch_caps(l);
    if(!worker_begin(&c->sandbox,&c->thread,0)) {
        worker_release(&c->sandbox,0);
        goto refuse;
    }
    p->cpu_left_ns-=cpu;
    c->parent=parent;
    c->handle=++process_serial;
    c->state=CHILD_LIVE;
    return c->handle;
refuse:
    (void)launch_release_files(&c->sandbox);
    (void)efs_lease_close(&fs,executable);
    clear(l,sizeof(*l));
    return 0;
}
static void process_request(gu_sandbox *sandbox,gu_thread *thread,uint64_t op,gu_mail *mailbox) {
    struct frame *regs=&thread->regs;
    if(op==GU_SPAWN) {
        gu_spawn_request q;
        bytes(&q,mailbox->q.bytes,sizeof(q));
        regs->rax=process_spawn(sandbox,&q);
        return;
    }
    process_child *c=process_find(sandbox,regs->rdi);
    if(!c) return;
    if(op==GU_CHILD_END) {
        if(c->state==CHILD_LIVE) process_finish(c,GU_CHILD_ENDED);
        regs->rax=1;
    } else if(op==GU_CHILD_CLOSE) {
        if(c->state==CHILD_ENDED) {
#ifdef EIDOLON_AP_EXEC
            c->state=c->sandbox.launch.retain_frames?CHILD_QUARANTINED:CHILD_FREE;
#else
            c->state=CHILD_FREE;
#endif
            c->parent=0;
            c->handle=0;
            regs->rax=1;
        }
    } else if(op==GU_CHILD_WAIT && regs->rsi<=GU_LAUNCH_TIME_MAX_MS) {
        if(c->state==CHILD_ENDED) {
            bytes(mailbox->q.bytes,&c->result,sizeof(c->result));
            regs->rax=GU_CHILD_COMPLETE;
        } else {
            regs->rax=GU_CHILD_PENDING;
            if(regs->rsi) {
                launch_state *l=&sandbox->launch;
                const uint64_t now=clk_monotonic_ns(&boot_clock);
                const uint64_t wait=regs->rsi*UINT64_C(1000000);
                thread->waiting_for=c->handle;
                thread->wait_until=(now<l->deadline_ns && wait<l->deadline_ns-now)?now+wait:l->deadline_ns;
            }
        }
    }
}
static int process_ready(gu_sandbox *s,gu_thread *thread) {
    launch_state *l=&s->launch;
    if(launch_expired(s)) return 1;
#ifdef EIDOLON_AP_EXEC
    if(thread->input_op) {
        if(thread->input_op!=GU_KEY || clk_monotonic_ns(&boot_clock)<thread->input_until) return 0;
        thread->input_op=0;
    }
#endif
    if(thread->waiting_for) {
        process_child *c=process_find(s,thread->waiting_for);
        if(c && c->state==CHILD_ENDED) {
            bytes(thread->mail_snapshot->q.bytes,&c->result,sizeof(c->result));
            thread->regs.rax=GU_CHILD_COMPLETE;
        } else if(c && clk_monotonic_ns(&boot_clock)<thread->wait_until) return 0;
        else if(!c) thread->regs.rax=GU_CHILD_REFUSED;
        thread->waiting_for=0;
    }
    return l->cpu_left_ns || !process_has_live_child(s);
}
static gu_thread *process_select_thread(gu_sandbox *s,gu_thread *primary) {
#ifdef EIDOLON_AP_EXEC
    if(s->launch.stranded) return primary;
#endif
    for(unsigned k=0;k<=GU_EXTRA_THREADS;k++) {
        const unsigned at=s->thread_cursor;
        s->thread_cursor=(at+1)%(GU_EXTRA_THREADS+1);
        process_thread *secondary=at?process_find_thread(s,at):0;
        gu_thread *candidate=at?(secondary?&secondary->thread:0):primary;
        if(!candidate) continue;
#ifdef EIDOLON_AP_EXEC
        if(candidate->ap_ready) return candidate;
        ap_slice *job=worker_ap_thread(s,candidate);
        if(job) {
            if(ap_resident_done(job->slot-1)) return candidate;
            if(clk_monotonic_ns(&boot_clock)-job->submitted>=AP_LEASE_TIMEOUT_NS) {
                worker_ap_offline(job);
                return primary;
            }
            continue;
        }
#endif
        if(process_ready(s,candidate)) return candidate;
    }
    return 0;
}
static void process_end_root(gu_sandbox *root) {
#ifdef EIDOLON_AP_EXEC
    worker_ap_quiesce(root,1);
#endif
    process_drop_children(root);
    process_drop_threads(root);
    worker_release(root,0);
}
static int process_tick(gu_sandbox *root,gu_thread *primary,unsigned *cursor) {
    unsigned tried=0;
    for(unsigned attempt=0;attempt<=PROCESS_CHILDREN;attempt++) {
        unsigned chosen=PROCESS_CHILDREN+1;
#ifdef EIDOLON_AP_EXEC
        uint64_t minimum=UINT64_MAX;
#endif
        for(unsigned j=0;j<=PROCESS_CHILDREN;j++) {
            const unsigned slot=(*cursor+j)%(PROCESS_CHILDREN+1);
            if(tried&(1u<<slot)) continue;
            const process_child *c=slot?&process_children[slot-1]:0;
            if(c && (c->state!=CHILD_LIVE || c->sandbox.launch.root!=root)) continue;
#ifdef EIDOLON_AP_EXEC
            if(root->launch.pool) {
                const gu_sandbox *s=c?&c->sandbox:root;
                if(chosen==PROCESS_CHILDREN+1 || s->launch.virtual_time<minimum) {
                    minimum=s->launch.virtual_time;
                    chosen=slot;
                }
                continue;
            }
#endif
            chosen=slot;
            break;
        }
        if(chosen==PROCESS_CHILDREN+1) return 0;
        tried|=1u<<chosen;
        *cursor=(chosen+1)%(PROCESS_CHILDREN+1);
        process_child *c=chosen?&process_children[chosen-1]:0;
        gu_sandbox *s=c?&c->sandbox:root;
        gu_thread *t=process_select_thread(s,c?&c->thread:primary);
        if(!t) continue;
        const int outcome=worker_step(s,t,0);
        if(outcome==WORKER_PENDING) continue;
        if(outcome==WORKER_SUBMITTED) return 1;
        if(outcome==WORKER_RESUME) {
#ifdef EIDOLON_AP_EXEC
            if(!s->launch.detached)
#endif
                if(process_has_peers(s)) worker_line_end(s);
            return 1;
        }
        if(outcome==WORKER_THREAD_EXIT) {
            process_end_thread(s,t->mail_index);
            return 1;
        }
        if(c) process_finish(c,process_reason(c->sandbox.launch.reason));
        else {
            process_end_root(root);
            return -1;
        }
        return 1;
    }
    return 0;
}
static int process_schedule(gu_sandbox *root,gu_thread *thread) {
    if(!worker_begin(root,thread,0)) {
        worker_release(root,0);
        return WORKER_EXIT;
    }
    unsigned cursor=0,idle=0;
    for(;;) {
#ifdef EIDOLON_AP_EXEC
        (void)background_tick();
#endif
        const int result=process_tick(root,thread,&cursor);
        if(result<0) return WORKER_EXIT;
        if(result) idle=0;
        else if(++idle>=PROCESS_CHILDREN+1) { timed_sleep(); idle=0; }
    }
}

#ifdef EIDOLON_AP_EXEC
typedef struct {
    gu_sandbox sandbox;
    gu_thread thread;
    uint64_t id,generation;
    unsigned cursor;
} detached_root;
static detached_root background[DETACHED_ROOTS];
static unsigned background_cursor;
static uint64_t background_serial;
static void background_finish(detached_root *root) {
    gu_sandbox *s=&root->sandbox;
    worker_line_end(s);
    const int closed=efs_lease_close(&fs,s->launch.exec_lease)==EFS_OK;
    const int released=launch_release_files(s);
    if((!closed || !released) && !s->launch.reason) s->launch.reason="storage-error";
    serial_write("EIDOLON_BG_END id="); serial_dec(root->id,1); serial_write("\n");
    launch_report(s,root->generation);
    if(!s->launch.retain_frames) clear(&s->launch,sizeof(s->launch));
    root->id=0;
}
static unsigned pool_runnable_mask(void) {
    unsigned mask=0;
    if(worker_sandbox.launch.active && worker_sandbox.launch.pool)
        mask|=1u<<worker_sandbox.launch.pool;
    for(unsigned i=0;i<DETACHED_ROOTS;i++)
        if(background[i].id && background[i].sandbox.launch.pool)
            mask|=1u<<background[i].sandbox.launch.pool;
    return mask;
}
static void pool_recall(void) {
    const unsigned eligible=pool_runnable_mask();
    for(unsigned i=0;i<ap_resident_count();i++) {
        ap_slice *job=&ap_slices[i];
        if(!job->owner || job->offline || job->recalling || !job->pool_slice.id) continue;
        const unsigned owner=cp_owner(&core_pools,job->slot);
        const cp_pool *p=&core_pools.pools[job->pool_slice.id];
        const unsigned bit=1u<<job->slot;
        const int reassigned=!job->pool_slice.borrowed &&
            ((p->kind==CP_DEDICATED && !(p->mask&bit)) ||
             (p->kind==CP_QUOTA && !(core_pools.shared&bit)));
        const int owed=job->pool_slice.borrowed && (core_pools.shared&bit) &&
                       cp_has_guarantee(&core_pools,eligible,clk_monotonic_ns(&boot_clock));
        if(!reassigned && !(job->pool_slice.borrowed && ((owner && (eligible&(1u<<owner))) || owed)))
            continue;
        job->recalling=1;
        __atomic_store_n(&job->stop,1u,__ATOMIC_RELEASE);
        if(!ap_resident_done(i) && !ap_resident_interrupt(i)) worker_ap_offline(job);
        serial_write("EIDOLON_POOL_RECALL slot=");
        serial_hex_width(job->slot,2);
        serial_write("\n");
    }
}
static int background_tick(void) {
    pool_recall();
    unsigned tried=0,active_count=0;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) {
        unsigned chosen=DETACHED_ROOTS;
        for(unsigned j=0;j<DETACHED_ROOTS;j++) {
            const unsigned at=(background_cursor+j)%DETACHED_ROOTS;
            if((tried&(1u<<at)) || !background[at].id) continue;
            if(chosen==DETACHED_ROOTS ||
               background[at].sandbox.launch.tree_virtual_time<background[chosen].sandbox.launch.tree_virtual_time)
                chosen=at;
        }
        if(chosen==DETACHED_ROOTS) break;
        tried|=1u<<chosen;
        ++active_count;
        detached_root *root=&background[chosen];
        if(process_tick(&root->sandbox,&root->thread,&root->cursor)<0) background_finish(root);
    }
    background_cursor=(background_cursor+1)%DETACHED_ROOTS;
    return active_count!=0;
}
static int pool_other_holder(unsigned id,const gu_sandbox *root) {
    if(root!=&worker_sandbox && worker_sandbox.launch.active && worker_sandbox.launch.pool==id)
        return 1;
    for(unsigned i=0;i<DETACHED_ROOTS;i++)
        if(background[i].id && &background[i].sandbox!=root && background[i].sandbox.launch.pool==id)
            return 1;
    return 0;
}
static void pool_changed(const char *action) {
    serial_write("EIDOLON_POOL_CHANGED ");
    serial_write(action);
    serial_write(" time-ns=");
    serial_dec(clk_monotonic_ns(&boot_clock),1);
    serial_write("\n");
}
static unsigned pool_value(const char **at,uint64_t *value) {
    const char *p=*at;
    while(*p==' ') ++p;
    const char *end=p;
    while(*end && *end!=' ') ++end;
    if(!launch_decimal(p,(unsigned)(end-p),value)) return 0;
    while(*end==' ') ++end;
    *at=end;
    return 1;
}
static void pool_command(const char *cmd) {
    if(equals(cmd,"show")) {
        serial_write("EIDOLON_POOL_CORES usable=");
        serial_hex_width(core_pools.usable,core_pools.usable>255?4:2);
        serial_write(" shared="); serial_hex_width(core_pools.shared,core_pools.shared>255?4:2); serial_write("\n");
        for(unsigned i=1;i<CP_POOLS;i++) {
            const cp_pool *p=&core_pools.pools[i];
            if(!p->kind) continue;
            serial_write("EIDOLON_POOL id="); serial_dec(i,1);
            if(p->kind==CP_DEDICATED) {
                serial_write(" dedicated="); serial_hex_width(p->mask,p->mask>255?4:2);
            } else {
                serial_write(" milli="); serial_dec(p->quota,1);
                serial_write(" next="); serial_dec(p->next_quota,1);
            }
            serial_write(" flags="); serial_dec(p->flags,1); serial_write("\n");
        }
        return;
    }
    const char *p=cmd;
    while(*p && *p!=' ') ++p;
    const unsigned verb=(unsigned)(p-cmd);
    uint64_t a=0,b=0;
    if(!pool_value(&p,&a)) goto refuse;
    if(launch_is(cmd,verb,"shared") && !*p) {
        if(a<=UINT32_MAX && cp_set_shared(&core_pools,(unsigned)a)) { pool_changed("shared"); return; }
        goto refuse;
    }
    if(launch_is(cmd,verb,"drop") && !*p) {
        if(!a || a>=CP_POOLS || (pool_runnable_mask()&(1u<<(unsigned)a))) goto refuse;
        for(unsigned i=0;i<ap_resident_count();i++) if(ap_slices[i].owner && ap_slices[i].pool_slice.id==a)
            goto refuse;
        if(cp_drop(&core_pools,(unsigned)a)) { pool_changed("drop"); return; }
        goto refuse;
    }
    if(!pool_value(&p,&b)) goto refuse;
    if((launch_is(cmd,verb,"move") || launch_is(cmd,verb,"weight")) && !*p) {
        if(!a || !b) goto refuse;
        for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==a) {
            launch_state *l=&background[i].sandbox.launch;
            if(!l->pool) goto refuse;
            if(launch_is(cmd,verb,"move")) {
                if(b>=CP_POOLS || !core_pools.pools[b].kind ||
                   pool_has_quota_carve(l->pool,&background[i].sandbox) ||
                   pool_has_quota_carve((unsigned)b,0) || pool_carves((unsigned)b,0)) goto refuse;
                const unsigned carved=pool_carves(l->pool,&background[i].sandbox);
                if(carved && (core_pools.pools[b].kind!=CP_DEDICATED ||
                              pool_other_holder((unsigned)b,&background[i].sandbox) ||
                              (carved&~core_pools.pools[b].mask) || carved==core_pools.pools[b].mask))
                    goto refuse;
                l->pool=(unsigned)b;
                pool_changed("move");
                return;
            }
            if(b>1024) goto refuse;
            l->weight=(unsigned)b;
            pool_changed("weight");
            return;
        }
        goto refuse;
    }
    if(!a || a>=CP_POOLS || b>UINT32_MAX) goto refuse;
    if(launch_is(cmd,verb,"dedicated")) {
        const unsigned flags=!*p?CP_LEND|CP_BORROW:
                             equals(p,"isolated")?CP_ISOLATED:equals(p,"fixed")?0:
                             equals(p,"lend")?CP_LEND:equals(p,"borrow")?CP_BORROW:UINT32_MAX;
        const unsigned carved=pool_carves((unsigned)a,0);
        if((!carved || ((carved&~(unsigned)b)==0 && carved!=(unsigned)b)) &&
           cp_set_dedicated(&core_pools,(unsigned)a,(unsigned)b,flags)) {
            pool_changed("dedicated");
            return;
        }
    } else if(launch_is(cmd,verb,"quota")) {
        if(pool_has_quota_carve((unsigned)a,0)) goto refuse;
        const unsigned flags=!*p?CP_BORROW:equals(p,"fixed")?0:UINT32_MAX;
        if(cp_set_quota(&core_pools,(unsigned)a,(unsigned)b,flags,clk_monotonic_ns(&boot_clock))) {
            pool_changed("quota");
            return;
        }
    }
refuse:
    serial_write("EIDOLON_POOL_REFUSED invalid-or-busy\n");
}
static void background_list(void) {
    unsigned active_count=0;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id) {
        ++active_count;
        serial_write("EIDOLON_BG_JOB id="); serial_dec(background[i].id,1); serial_write("\n");
    }
    serial_write("EIDOLON_BG_JOBS live="); serial_dec(active_count,1);
    serial_write(" idle-halts="); serial_dec(background_halts,1); serial_write("\n");
}
static void revoke_file_lease(gu_sandbox *s,uint64_t serial) {
    for(unsigned i=0;i<s->launch.nfiles;i++) {
        if(s->launch.files[i].lease!=serial) continue;
        s->launch.files[i].handle=0;
        s->launch.files[i].lease=0;
        s->launch.files[i].origin=0;
        (void)efs_lease_close(&fs,serial);
    }
}
/* Close every file in one sandbox that was opened through a directory. */
static void revoke_file_origin(gu_sandbox *s,uint64_t origin) {
    for(unsigned i=0;i<s->launch.nfiles;i++) {
        if(s->launch.files[i].origin!=origin || !s->launch.files[i].lease) continue;
        const uint64_t serial=s->launch.files[i].lease;
        s->launch.files[i].handle=s->launch.files[i].lease=s->launch.files[i].origin=0;
        (void)efs_lease_close(&fs,serial);
    }
}
static void background_revoke(const char *arg) {
    uint64_t id=0,handle=0;
    if(!pool_value(&arg,&id) || !pool_value(&arg,&handle) || *arg || !id || !handle) goto refuse;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
        gu_sandbox *root=&background[i].sandbox;
        /* A file handle revokes that file; the directory handle revokes the
           directory and every file opened through it. Each file is revoked
           wherever it was passed on in the tree. */
        const int directory=handle==root->launch.dir.handle;
        const uint64_t serial=directory?0:process_file(&root->launch,handle);
        if(!directory && !serial) goto refuse;
        worker_ap_quiesce(root,0);
        for(unsigned j=0;j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=root) continue;
            worker_ap_quiesce(&c->sandbox,0);
        }
        for(unsigned j=0;j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=root) continue;
            if(directory) revoke_file_origin(&c->sandbox,handle);
            else revoke_file_lease(&c->sandbox,serial);
        }
        if(directory) {
            revoke_file_origin(root,handle);
            clear(&root->launch.dir,sizeof(root->launch.dir));
        } else revoke_file_lease(root,serial);
        serial_write("EIDOLON_BG_GRANT_REVOKED\n");
        return;
    }
refuse:
    serial_write("EIDOLON_BG_REFUSED unknown-job-or-grant\n");
}
static gu_thread *input_waiter(gu_sandbox *s,gu_thread *primary,int key) {
    if(primary->input_op && ((primary->input_op==GU_KEY)==key)) return primary;
    for(unsigned i=1;i<=GU_EXTRA_THREADS;i++) {
        process_thread *t=process_find_thread(s,i);
        if(t && t->thread.input_op && ((t->thread.input_op==GU_KEY)==key)) return &t->thread;
    }
    return 0;
}
static void background_input(const char *arg,int key) {
    uint64_t id=0,code=0;
    const char *separator=arg;
    while(*separator && *separator!=' ') ++separator;
    if(!launch_decimal(arg,(unsigned)(separator-arg),&id) || !id) goto refuse;
    arg=*separator?separator+1:separator;
    if(key && (!pool_value(&arg,&code) || !code || code>UINT16_MAX ||
               (arg[0] && (arg[1] || (unsigned char)arg[0]<32 || (unsigned char)arg[0]>=127))))
        goto refuse;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
        detached_root *root=&background[i];
        gu_sandbox *owner=&root->sandbox;
        gu_thread *t=input_waiter(owner,&root->thread,key);
        for(unsigned j=0;!t && j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=&root->sandbox) continue;
            t=input_waiter(&c->sandbox,&c->thread,key);
            if(t) owner=&c->sandbox;
        }
        if(!(owner->launch.granted&GU_CAP_INPUT) || owner->launch.stranded) goto refuse;
        if(key) {
            if(!owner->launch.virtual_capture) goto refuse;
            gu_key evt={.key=(uint16_t)code,.down=1,.text_len=arg[0]!=0,
                         .text={(uint8_t)arg[0]},.name="console"};
            if(t) {
                bytes(t->mail_snapshot->q.bytes,&evt,sizeof(evt));
                t->regs.rax=1;
            } else {
                if(owner->launch.queued_key) goto refuse;
                owner->launch.virtual_key=evt;
                owner->launch.queued_key=1;
            }
        } else {
            if(!t) goto refuse;
            const size_t limit=t->input_op==GU_PASTE_LINE?EI_DATA:GU_LINE_BYTES;
            size_t n=0;
            while(arg[n] && n<limit) ++n;
            if(n>=limit) goto refuse;
            if(t->input_op==GU_PASTE_LINE)
                for(size_t j=0;j<n;j++) if(unsupported_byte((uint8_t)arg[j])) goto refuse;
            bytes(t->mail_snapshot->q.bytes,arg,n+1);
            t->regs.rax=n;
        }
        if(t) t->input_op=0;
        serial_write("EIDOLON_JOB_INPUT accepted\n");
        return;
    }
refuse:
    serial_write("EIDOLON_JOB_INPUT refused\n");
}
static void background_end(const char *arg) {
    unsigned len=0;
    while(arg[len]) ++len;
    uint64_t id=0;
    if(launch_decimal(arg,len,&id) && id)
        for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
            detached_root *root=&background[i];
            root->sandbox.launch.reason="ended-by-console";
            process_end_root(&root->sandbox);
            sandbox_discard(&root->sandbox);
            background_finish(root);
            return;
        }
    serial_write("EIDOLON_BG_REFUSED unknown-job\n");
}
#endif
static void run_command(const char *cmd,int detach) {
    gu_sandbox *s=&worker_sandbox;
#ifdef EIDOLON_AP_EXEC
    detached_root *root=0;
#else
    (void)detach;
#endif
    char path[GU_ARG_BYTES_MAX+1];
    char argument[GU_ARG_COUNT_MAX][GU_ARG_BYTES_MAX+1];
    const char *argv[GU_ARG_COUNT_MAX];
    char file_path[GU_LAUNCH_FILES_MAX][GU_ARG_BYTES_MAX+1];
    char dir_path[GU_ARG_BYTES_MAX+1], write_path[GU_ARG_BYTES_MAX+1];
    unsigned argc=0, nfiles=0, ndirs=0, nwrites=0;
    uint64_t time_ms=GU_LAUNCH_TIME_DEFAULT_MS, memory=GU_LAUNCH_MEMORY_DEFAULT;
    uint64_t granted=GU_CAP_CONSOLE;
#ifdef EIDOLON_MODEL_LINK
    /* The system setting, unless this launch names its own. */
    uint64_t model_wait=setting_get(&gk_settings,SET_MODEL_WAIT_SECONDS,SETTINGS_SYSTEM,0);
#endif
    const char *p=cmd;
    int have_path=0;
#ifdef EIDOLON_AP_EXEC
    unsigned ap_slot=0,child_ap=0,pool=0;
#endif
    for(;;) {
        while(*p==' ') ++p;
        if(!*p) break;
        const char *at=p;
        while(*at && *at!=' ') ++at;
        const unsigned n=(unsigned)(at-p);
        if(!have_path && n>2 && p[0]=='-' && p[1]=='-') {
            const char *value=p+n;
            while(*value==' ') ++value;
            const char *end=value;
            while(*end && *end!=' ') ++end;
            const unsigned vn=(unsigned)(end-value);
            if(launch_is(p,n,"--grant")) {
                unsigned start=0;
                for(unsigned i=0;i<=vn;i++) {
                    if(i<vn && value[i]!=',') continue;
                    const unsigned len=i-start;
                    const char *item=value+start;
                    start=i+1;
                    if(!len) { launch_refused("capability-not-granted"); return; }
                    if(launch_is(item,len,"console")) granted|=GU_CAP_CONSOLE;
                    else if(launch_is(item,len,"input")) granted|=GU_CAP_INPUT;
                    else if(launch_is(item,len,"clock")) granted|=GU_CAP_CLOCK;
                    else if(launch_is(item,len,"random")) granted|=GU_CAP_RANDOM;
                    else if(launch_is(item,len,"spawn")) granted|=GU_CAP_SPAWN;
                    else if(launch_is(item,len,"threads")) granted|=GU_CAP_THREADS;
#ifdef EIDOLON_MODEL_LINK
                    else if(launch_is(item,len,"model")) granted|=GU_CAP_MODEL;
#endif
                    else if(len>5 && launch_is(item,5,"file:")) {
                        const unsigned fn=len-5;
                        if(!fn || fn>GU_ARG_BYTES_MAX || nfiles==GU_LAUNCH_FILES_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<fn;j++) file_path[nfiles][j]=item[5+j];
                        file_path[nfiles][fn]=0;
                        ++nfiles;
                    } else if(len>4 && launch_is(item,4,"dir:")) {
                        const unsigned dn=len-4;
                        if(dn>GU_ARG_BYTES_MAX || ndirs==GU_LAUNCH_DIRS_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<dn;j++) dir_path[j]=item[4+j];
                        dir_path[dn]=0;
                        ++ndirs;
                    } else if(len>6 && launch_is(item,6,"write:")) {
                        const unsigned wn=len-6;
                        if(wn>GU_ARG_BYTES_MAX || nwrites==GU_LAUNCH_WRITES_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<wn;j++) write_path[j]=item[6+j];
                        write_path[wn]=0;
                        ++nwrites;
                    } else { launch_refused("capability-not-granted"); return; }
                }
                if(!vn) { launch_refused("capability-not-granted"); return; }
#ifdef EIDOLON_AP_EXEC
            } else if(launch_is(p,n,"--pool")) {
                uint64_t parsed=0;
                if(!launch_decimal(value,vn,&parsed) || !parsed || parsed>=CP_POOLS ||
                   !core_pools.pools[parsed].kind) { launch_refused("core-pool-unavailable"); return; }
                pool=(unsigned)parsed;
            } else if(launch_is(p,n,"--ap") || launch_is(p,n,"--child-ap")) {
                uint64_t parsed=0;
                if(!launch_decimal(value,vn,&parsed) || !parsed || parsed>ap_resident_count() || !(core_pools.usable&(1u<<(unsigned)parsed))) {
                    launch_refused("application-processor-unavailable"); return;
                }
                if(launch_is(p,n,"--ap")) ap_slot=(unsigned)parsed;
                else child_ap=(unsigned)parsed;
#endif
#ifdef EIDOLON_MODEL_LINK
            } else if(launch_is(p,n,"--model-wait")) {
                if(!launch_decimal(value,vn,&model_wait) || !model_wait) { launch_refused("invalid-option"); return; }
                if(model_wait>GU_MODEL_WAIT_MAX_SECONDS) { launch_refused("over-budget"); return; }
#endif
            } else if(launch_is(p,n,"--time") || launch_is(p,n,"--memory")) {
                uint64_t parsed=0;
                const uint64_t limit=launch_is(p,n,"--time")?GU_LAUNCH_TIME_MAX_MS:
                                                              GU_LAUNCH_MEMORY_MAX;
                if(!launch_decimal(value,vn,&parsed)) { launch_refused("invalid-option"); return; }
                /* Every launch has a finite, positive deadline. */
                if(launch_is(p,n,"--time") && !parsed) { launch_refused("invalid-option"); return; }
                if(parsed>limit) { launch_refused("over-budget"); return; }
                if(launch_is(p,n,"--time")) time_ms=parsed; else memory=parsed;
            } else { launch_usage(); return; }
            p=end;
            continue;
        }
        if(!have_path) {
            if(n>GU_ARG_BYTES_MAX) { launch_refused("path-too-long"); return; }
            if(n<6) { launch_refused("path-outside-work"); return; }
            for(unsigned i=0;i<n;i++) path[i]=p[i];
            path[n]=0;
            argv[argc++]=path;
            have_path=1;
        } else {
            if(argc==GU_ARG_COUNT_MAX || n>GU_ARG_BYTES_MAX) { launch_refused("over-budget"); return; }
            for(unsigned i=0;i<n;i++) argument[argc][i]=p[i];
            argument[argc][n]=0;
            argv[argc]=argument[argc];
            ++argc;
        }
        p=at;
    }
    if(!have_path) { launch_usage(); return; }
#ifdef EIDOLON_MODEL_LINK
    if((granted&GU_CAP_MODEL) && (detach || (granted&(GU_CAP_SPAWN|GU_CAP_THREADS)))) {
        launch_refused("model-needs-foreground-launch"); return;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    {
        for(unsigned i=0;i<DETACHED_ROOTS;i++)
            if(!background[i].id && !background[i].sandbox.launch.retain_frames) {
                root=&background[i];
                break;
            }
        if(!root || background_serial==UINT64_MAX) { launch_refused("background-slots"); return; }
        s=&root->sandbox;
    }
    if(pool && (pool_has_quota_carve(pool,0) || pool_carves(pool,0))) {
        launch_refused("core-pool-has-live-carve"); return;
    }
    if(pool && (ap_slot || child_ap)) { launch_refused("conflicting-cpu-placement"); return; }
    if(detach && (granted&GU_CAP_INPUT)) { launch_refused("use-run-for-interactive-input"); return; }
#endif
#ifndef EIDOLON_NATIVE_BROKER_FS
    if(nwrites) { launch_refused("capability-not-granted"); return; }
#endif
    /* The draft belongs to the controller's foreground sandbox, and the
       process scheduler does not seal one, so a write grant needs a plain
       foreground launch. */
    if(nwrites && (s!=&worker_sandbox || (granted&(GU_CAP_SPAWN|GU_CAP_THREADS))
#ifdef EIDOLON_AP_EXEC
                   || root || ap_slot || child_ap || pool
#endif
                   )) { launch_refused("write-needs-foreground-launch"); return; }
    clear(&s->launch,sizeof(s->launch));
    if(!prefix(path,"/work/")) { launch_refused("path-outside-work"); return; }
    if(!boot_clock.calibrated) { launch_refused("time-source-unavailable"); return; }
    if(worker_draft_pending(s)) { launch_refused("worker-draft-pending"); return; }
    uint64_t lease=0;
    efs_info file;
    const efs_rc opened=efs_lease_open(&fs,path,&lease,&file);

    if(opened) {
        launch_refused(opened==EFS_STATE?"storage-unavailable":"file-unavailable");
        return;
    }
    launch_pin pin;
    pin.generation=efs_generation(&fs);
    const efs_rc pinned=efs_target_file(&fs,path,&pin.target);
    if(pinned!=EFS_OK) {
        (void)efs_lease_close(&fs,lease);
        /* A pin needs stable object identities: a volume still on
           sequential identities cannot be pinned, which is not the same
           as the file being absent. */
        launch_refused(pinned==EFS_UNSUPPORTED?"identity-unavailable":"file-unavailable");
        return;
    }
    gu_static_elf_info layout;
    const int oversize=file.size>GU_RT_STATIC_ELF_FILE_MAX;
    const gu_elf_check checked=oversize?GU_ELF_INVALID:
        gu_rt_inspect_static_read(elf_check_read,&lease,(size_t)file.size,&layout);
    if(checked==GU_ELF_IO) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("storage-error");
        return;
    }
    if(checked!=GU_ELF_OK) {
        (void)efs_lease_close(&fs,lease);
        launch_refused(oversize?"file-too-large":"unsupported-layout");
        return;
    }
    /* Zero-filled statics are mapped under the memory budget. */
    if(layout.mapped_pages>FP_NATIVE_IMAGE_FRAMES || (uint64_t)layout.static_pages*PAGE>memory) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("over-budget");
        return;
    }
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_rebind) { launch_fixture_rebind=0; launch_rebind(path); }
#endif
    if(launch_changed(&pin,path)) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("changed-since-check");
        return;
    }
    for(unsigned i=0;i<nfiles;i++) {
        uint64_t file_lease=0;
        efs_info info;
        if(!prefix(file_path[i],"/work/") || efs_lease_open(&fs,file_path[i],&file_lease,&info)!=EFS_OK) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        s->launch.files[i].handle=i+1;
        s->launch.files[i].lease=file_lease;
        ++s->launch.nfiles;
    }
    s->launch.next_handle=s->launch.nfiles;
    if(ndirs) {
        /* Resolved once: the grant is this directory object at this
           binding, under /work/, on a volume with stable identities. */
        const size_t dn=dir_name_length(dir_path);
        if(!prefix(dir_path,"/work/") || !dn || dir_path[dn-1]=='/' ||
           efs_target_directory(&fs,dir_path,&s->launch.dir.target)!=EFS_OK) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        bytes(s->launch.dir.anchor,dir_path,dn+1);
        s->launch.dir.handle=++s->launch.next_handle;
    }
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(nwrites) {
        /* One existing, singly bound file under /work/, by identity. */
        if(!prefix(write_path,"/work/") || efs_single_file(&fs,0,write_path)!=EFS_OK ||
           efs_target_file(&fs,write_path,&s->launch.write.target)!=EFS_OK ||
           !nf_target_writable(&fs,&s->launch.write.target)) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        s->launch.write.handle=++s->launch.next_handle;
    }
#endif
#if EIDOLON_LAUNCH_TEST
    launch_payload_reads=0;
#endif
    s->launch.read=launch_payload_reader;
    s->launch.exec_lease=lease;
    s->launch.ctx=&s->launch.exec_lease;
    s->launch.size=(size_t)file.size;
    s->launch.args=argv;
    s->launch.argc=argc;
    s->launch.time_ms=time_ms;
    s->launch.memory_bytes=memory;
#ifdef EIDOLON_MODEL_LINK
    s->launch.model_wait_seconds=(unsigned)model_wait;
#endif
    s->launch.granted=granted|(s->launch.nfiles?GU_CAP_FILE_READ:0)|
                      (s->launch.dir.handle?GU_CAP_DIR_READ:0)|
                      (s->launch.write.handle?GU_CAP_FILE_WRITE:0);
    s->launch.frame_parent=FRAME_SEED_NATIVE_PARENT;
    s->launch.managed=(granted&(GU_CAP_SPAWN|GU_CAP_THREADS))!=0;
#ifdef EIDOLON_AP_EXEC
    s->launch.ap_slot=ap_slot;
    s->launch.child_ap=child_ap?child_ap:ap_slot;
    if(ap_slot || pool) s->launch.managed=1;
    s->launch.pool=pool;
    s->launch.weight=1;
    s->launch.detached=(unsigned)(root!=0);
    if(root) s->launch.managed=1;
#endif
    launch_caps(&s->launch);
    s->launch.status=0;
    s->launch.reason=0;
    s->launch.maps_denied=0;
    const uint64_t now_ns=clk_monotonic_ns(&boot_clock);
    const uint64_t interval_ns=time_ms*UINT64_C(1000000);
    if(interval_ns>UINT64_MAX-now_ns) {
        (void)launch_release_files(s);
        (void)efs_lease_close(&fs,lease);
        launch_refused("time-budget-unavailable");
        return;
    }
    s->launch.deadline_ns=now_ns+interval_ns;
    s->launch.cpu_left_ns=interval_ns;
    s->launch.active=1;
    s->launch.root=s;
    const uint64_t generation=pin.generation;
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_LAUNCH_BEGIN path="); serial_write(path);
    serial_write(" argc="); serial_dec(argc,1);
    serial_write(" pages="); serial_dec(layout.mapped_pages,1);
    serial_write(" caps="); serial_dec(s->launch.ncaps,1);
    serial_write(" generation="); serial_hex_width(generation,4);
    serial_write("\n");
    KLOG_END();
#ifdef EIDOLON_AP_EXEC
    if(root) {
        root->cursor=0;
        uint64_t lead=UINT64_MAX;
        for(unsigned i=0;i<DETACHED_ROOTS;i++)
            if(background[i].id && background[i].sandbox.launch.pool==pool &&
               background[i].sandbox.launch.tree_virtual_time<lead)
                lead=background[i].sandbox.launch.tree_virtual_time;
        if(lead!=UINT64_MAX) s->launch.tree_virtual_time=lead;
        root->generation=generation;
        root->id=++background_serial;
        if(!worker_begin(s,&root->thread,0)) {
            worker_release(s,0);
            background_finish(root);
            return;
        }
        s->launch.args=0;
        serial_write("EIDOLON_BG_START id="); serial_dec(root->id,1); serial_write("\n");
        return;
    }
#endif
    worker(0);
    s->launch.active=0;
    const int released=launch_release_files(s);
    const int closed=(efs_lease_close(&fs,lease)!=EFS_OK) || !released;
    if(closed && !s->launch.reason) s->launch.reason="storage-error";
    launch_report(s,generation);
    if(closed) {
        KLOG_BEGIN(LOG_STORAGE,LOG_WARN);
        serial_write("EIDOLON_LAUNCH_PIN_LOST reason=storage-error\n");
        KLOG_END();
    }
    clear(&s->launch,sizeof(s->launch));
}
#endif /* EIDOLON_LAUNCH_RESIDENT */
/* Controller maintenance: why storage cannot take a change now, or 0. */
static const char *maintenance_fenced(void) {
    if(worker_draft_pending(&worker_sandbox)) return "worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(!b_service_fs_ready()) return "storage-unavailable";
#endif
    return 0;
}
/* Replace one resident file under /system as its own publication. */
static const char *system_publish(const char *path,const void *data,size_t n,efs_rc *rc) {
    if((*rc=efs_begin(&fs,"/"))!=EFS_OK) return "draft-unavailable";
    *rc=efs_create(&fs,"/system",EFS_DIR);
    if(!*rc || *rc==EFS_EXISTS) *rc=efs_create(&fs,path,EFS_FILE);
    if(!*rc || *rc==EFS_EXISTS) *rc=efs_replace(&fs,path,data,n);
    if(!*rc) *rc=efs_commit(&fs,0,0);
    if(fs.editing) efs_discard(&fs);
    return *rc?"not-published":0;
}
#ifdef EIDOLON_BUILD_HANDOFF
#include "build_handoff.inc"
#endif
/* System settings, stored in /system/settings and applied at boot and on
   every change. A change is applied only once it is published. */
#define SETTINGS_PATH "/system/settings"
static settings gk_settings;
static char settings_text[SETTINGS_TEXT], settings_kept[SETTINGS_TEXT];
/* Lines for keys a newer build knows, or SETTINGS_UNKNOWN_OVERFLOW. */
static size_t settings_kept_n;
/* Only an absent or fully read store permits an implicit replacement. */
static efs_rc settings_load_error=EFS_STATE;
static void storage_interrupts(unsigned);
static void settings_apply(void) {
    console_set_layout(setting_get(&gk_settings,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,0)?KBD_UK:KBD_US);
    klog_console_level=setting_get(&gk_settings,SET_LOG_CONSOLE,SETTINGS_SYSTEM,0);
    storage_interrupts(setting_get(&gk_settings,SET_STORAGE_INTERRUPTS,SETTINGS_SYSTEM,0));
}
static efs_rc settings_read(const char *path,settings *result,unsigned sandbox,
                            size_t *got,int *loaded,unsigned *ignored) {
    efs_info info;
    *got=0; *loaded=0; *ignored=0;
    settings_init(result);
    efs_rc rc=efs_stat(&fs,0,0,path,&info);
    if(rc==EFS_MISSING) return EFS_OK;
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size>sizeof(settings_text)) return EFS_FORMAT;
    rc=efs_read(&fs,0,path,0,settings_text,(size_t)info.size,got);
    if(rc || *got!=info.size) return rc?rc:EFS_IO;
    *loaded=sandbox?settings_load_sandbox(result,settings_text,*got,ignored):
                    settings_load(result,SETTINGS_SYSTEM,settings_text,*got,ignored);
    return *loaded<0?EFS_FORMAT:EFS_OK;
}
static void settings_boot(void) {
    size_t got;
    unsigned ignored;
    int loaded;
    settings_kept_n=0;
    const efs_rc rc=settings_read(SETTINGS_PATH,&gk_settings,0,&got,&loaded,&ignored);
    settings_load_error=rc;
    if(!rc) settings_kept_n=settings_unloaded(settings_text,got,settings_kept,sizeof(settings_kept),
                                              0,0,SETTINGS_SYSTEM,SETTINGS_KEYS);
    settings_apply();
    KLOG_BEGIN(LOG_KERNEL,rc || ignored?LOG_WARN:LOG_INFO);
    if(rc) {
        /* An unreadable store leaves every key at its default. */
        serial_write("EIDOLON_SETTINGS defaults reason=unreadable rc=");
        serial_hex_width((unsigned)rc,2);
    } else {
        serial_write("EIDOLON_SETTINGS system="); serial_dec((uint64_t)loaded,1);
        serial_write(" ignored="); serial_dec(ignored,1);
    }
    serial_write("\n");
    KLOG_END();
}
/* Set (value non-null) or clear one system setting: publish, then apply,
   then record who changed what in the log. Returns 1 when changed. */
static int setting_store(unsigned key,const char *value) {
    const setting_def *d=setting_def_of(key);
    if(settings_load_error) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_SETTING_REFUSED "); serial_write(d->name);
        serial_write(" settings-unreadable rc="); serial_hex_width((unsigned)settings_load_error,2);
        serial_write("; reboot to retry, or use settings reset to discard stored settings\n");
        KLOG_END();
        return 0;
    }
    uint32_t v=0;
    if(value && !setting_parse(key,value,&v)) {
        serial_write("setting refused: "); serial_write(d->name); serial_write(" cannot be ");
        serial_write(value); serial_write("\n");
        return 0;
    }
    settings next=gk_settings;
    if(value) setting_set(&next,SETTINGS_SYSTEM,key,v);
    else setting_unset(&next,SETTINGS_SYSTEM,key);
    size_t n=settings_save(&next,SETTINGS_SYSTEM,settings_text,sizeof(settings_text));
    efs_rc rc=EFS_OK;
    const char *why=maintenance_fenced();
    /* Append the kept lines only when proceeding and they fit; a refusal
       (fenced storage) must not copy anything. Lines for the key being
       changed, or for a key now written explicitly, are superseded. */
    size_t kept=0;
    if(!why) {
        if(!n && setting_def_of(key) && value) why="too-large"; /* known keys did not fit */
        else {
            kept=settings_kept_n==SETTINGS_UNKNOWN_OVERFLOW?SETTINGS_UNKNOWN_OVERFLOW:
                 settings_unloaded(settings_kept,settings_kept_n,settings_text+n,
                                   sizeof(settings_text)-n,0,&next,SETTINGS_SYSTEM,key);
            if(kept==SETTINGS_UNKNOWN_OVERFLOW) why="too-large";
            else n+=kept;
        }
    }
    if(!why) why=system_publish(SETTINGS_PATH,settings_text,n,&rc);
    if(!why) { /* the store now holds exactly these kept lines */
        bytes(settings_kept,settings_text+n-kept,kept);
        settings_kept_n=kept;
    }
    char was[SETTINGS_VALUE], now[SETTINGS_VALUE];
    unsigned from;
    setting_format(key,setting_get(&gk_settings,key,SETTINGS_SYSTEM,&from),was);
    KLOG_BEGIN(LOG_KERNEL,why?LOG_WARN:LOG_INFO);
    if(why) {
        serial_write("EIDOLON_SETTING_REFUSED "); serial_write(d->name); serial_write(" ");
        serial_write(why); serial_write(" rc="); serial_hex_width((unsigned)rc,2);
    } else {
        gk_settings=next;
        settings_apply();
        setting_format(key,setting_get(&gk_settings,key,SETTINGS_SYSTEM,0),now);
        serial_write("EIDOLON_SETTING "); serial_write(d->name); serial_write("="); serial_write(now);
        serial_write(value?" level=system":" level=default"); serial_write(" was="); serial_write(was);
        serial_write(" by=controller generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
    KLOG_END();
    return !why;
}
static int setting_change(unsigned key,const char *value) { return setting_store(key,value); }
/* The controller may explicitly replace the store with defaults. A refused
   or uncertain publication leaves the protection and running settings alone. */
static void settings_reset(void) {
    efs_rc rc=EFS_OK;
    const char *why=maintenance_fenced();
    if(!why) why=system_publish(SETTINGS_PATH,settings_text,0,&rc);
    if(why) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_SETTINGS_RESET_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        KLOG_END();
        return;
    }
    settings_init(&gk_settings);
    settings_kept_n=0;
    settings_load_error=EFS_OK;
    settings_apply();
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_SETTINGS_RESET defaults published generation=");
    serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    KLOG_END();
}
/* Controller-owned settings profiles for ordinary native Luau launches.
   The name selects presentation only, not a worker ID, path or any rights. */
#define SANDBOX_SETTINGS_PREFIX "/system/sandbox."
typedef char sandbox_settings_path[sizeof(SANDBOX_SETTINGS_PREFIX)+SETTINGS_SANDBOX_NAME];
static char sandbox_kept[SETTINGS_TEXT];
static void sandbox_settings_file(const char *name,sandbox_settings_path path) {
    static const char stem[]=SANDBOX_SETTINGS_PREFIX;
    size_t n=sizeof(stem)-1;
    bytes(path,stem,n);
    for(size_t i=0;;i++) if(!(path[n+i]=name[i])) break;
}
static const char *sandbox_settings_word(const char *p,char *word,size_t cap) {
    size_t i=0;
    while(*p && *p!=' ') {
        if(i+1==cap) return 0;
        word[i++]=*p++;
    }
    word[i]=0;
    return i?p:0;
}
static void sandbox_settings_refused(const char *name,const char *reason,efs_rc rc) {
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_SANDBOX_SETTING_REFUSED profile="); serial_write(name);
    serial_write(" "); serial_write(reason);
    serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    KLOG_END();
}
static efs_rc sandbox_settings_read(const char *name,settings *layer,size_t *got) {
    sandbox_settings_path path;
    int loaded;
    unsigned ignored;
    sandbox_settings_file(name,path);
    return settings_read(path,layer,1,got,&loaded,&ignored);
}
static uint32_t sandbox_layout(const settings *layer,unsigned *from) {
    /* An unreadable system store could have locked the key, so do not
       apply an override until the next trustworthy system-settings load. */
    return setting_for_sandbox(&gk_settings,settings_load_error?0:layer,SET_KEYBOARD_LAYOUT,from);
}
static void sandbox_settings_print(const char *name,const settings *layer,int changed) {
    unsigned from;
    char value[SETTINGS_VALUE];
    const uint32_t layout=sandbox_layout(layer,&from);
    setting_format(SET_KEYBOARD_LAYOUT,layout,value);
    serial_write(changed?"EIDOLON_SANDBOX_SETTING profile=":"sandbox setting profile=");
    serial_write(name); serial_write(" keyboard.layout="); serial_write(value);
    serial_write(from==SETTINGS_SANDBOX?" level=sandbox":from==SETTINGS_SYSTEM?" level=system":" level=default");
    if(setting_sandbox_locked(&gk_settings,SET_KEYBOARD_LAYOUT)) serial_write(" locked=system");
    if(changed) {
        serial_write(" by=controller generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
}
static void sandbox_settings_command(const char *cmd) {
    const unsigned list=prefix(cmd,"settings "), set=prefix(cmd,"set ");
    char name[SETTINGS_SANDBOX_NAME+1], keyname[48];
    const char *p=sandbox_settings_word(cmd+(list?17:set?12:14),name,sizeof(name));
    if(!p || !settings_sandbox_name_valid(name)) {
        serial_write("sandbox profile must be 1-24 lowercase letters, digits or interior hyphens\n");
        return;
    }
    if(list) {
        if(*p) { serial_write("usage: settings sandbox NAME\n"); return; }
        settings layer;
        size_t got;
        const efs_rc rc=sandbox_settings_read(name,&layer,&got);
        if(rc) sandbox_settings_refused(name,"profile-unreadable",rc);
        if(settings_load_error) sandbox_settings_refused(name,"system-settings-unreadable",settings_load_error);
        sandbox_settings_print(name,rc?0:&layer,0);
        return;
    }
    if(*p) p=sandbox_settings_word(p+1,keyname,sizeof(keyname)); else p=0;
    if(!p || (set?(*p!=' ' || !p[1]):*p!=0)) {
        serial_write(set?"usage: set sandbox NAME KEY VALUE\n":"usage: unset sandbox NAME KEY\n");
        return;
    }
    const int key=setting_find(keyname);
    if(key<0 || !setting_sandbox_allowed((unsigned)key)) {
        sandbox_settings_refused(name,"key-not-sandbox-scoped",EFS_DENIED); return;
    }
    if(settings_load_error) {
        sandbox_settings_refused(name,"system-settings-unreadable",settings_load_error); return;
    }
    if(setting_sandbox_locked(&gk_settings,(unsigned)key)) {
        sandbox_settings_refused(name,"locked-by-system",EFS_DENIED); return;
    }
    uint32_t v=0;
    if(set && !setting_parse((unsigned)key,p+1,&v)) {
        sandbox_settings_refused(name,"invalid-value",EFS_FORMAT); return;
    }
    const char *why=maintenance_fenced();
    if(why) { sandbox_settings_refused(name,why,EFS_OK); return; }
    settings layer;
    size_t got;
    efs_rc rc=sandbox_settings_read(name,&layer,&got);
    if(rc) { sandbox_settings_refused(name,"profile-unreadable",rc); return; }
    if(!set) {
        unsigned from;
        (void)setting_for_sandbox(&gk_settings,&layer,(unsigned)key,&from);
        /* Inherited already: don't create an empty profile or publish a
           rewrite of an existing profile merely to remove an absent key.
           A line for this key that this build cannot load (a newer
           build's value) still needs the rewrite that removes it. */
        const size_t others=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),
                                              1,0,SETTINGS_SANDBOX,(unsigned)key);
        const size_t all=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),
                                           1,0,SETTINGS_SANDBOX,SETTINGS_KEYS);
        if(from!=SETTINGS_SANDBOX && others==all) {
            sandbox_settings_print(name,&layer,0);
            return;
        }
    }
    if(set) (void)setting_set(&layer,SETTINGS_SANDBOX,(unsigned)key,v);
    else setting_unset(&layer,SETTINGS_SANDBOX,(unsigned)key);
    /* Keep what this build does not load from the profile, except lines
       for this key or for a key the rewrite writes explicitly. */
    const size_t kept=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),1,
                                        &layer,SETTINGS_SANDBOX,(unsigned)key);
    size_t n=settings_save(&layer,SETTINGS_SANDBOX,settings_text,sizeof(settings_text));
    if((set && !n) || kept>sizeof(settings_text)-n) {
        sandbox_settings_refused(name,"too-large",EFS_LIMIT); return;
    }
    bytes(settings_text+n,sandbox_kept,kept);
    sandbox_settings_path path;
    sandbox_settings_file(name,path);
    why=system_publish(path,settings_text,n+kept,&rc);
    if(why) { sandbox_settings_refused(name,why,rc); return; }
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    sandbox_settings_print(name,&layer,1);
    KLOG_END();
}
static void sandbox_worker(const char *name) {
    if(!settings_sandbox_name_valid(name)) {
        serial_write("usage: eid PROFILE (1-24 lowercase letters, digits or hyphens)\n");
        return;
    }
    settings layer;
    size_t got;
    const efs_rc rc=sandbox_settings_read(name,&layer,&got);
    if(rc) sandbox_settings_refused(name,"profile-unreadable",rc);
    /* There is exactly one interactive worker. Install its launch option
       for this incarnation, including actual key decoding, and restore
       the controller's layout after all worker exit paths. */
    const unsigned saved=console_layout();
    const uint32_t selected=sandbox_layout(rc?0:&layer,0);
    console_set_layout(selected?KBD_UK:KBD_US);
    worker(0);
    console_set_layout(saved);
}
static void settings_command(const char *cmd) {
    if(prefix(cmd,"settings sandbox ") || prefix(cmd,"set sandbox ") || prefix(cmd,"unset sandbox ")) {
        sandbox_settings_command(cmd); return;
    }
    if(equals(cmd,"settings reset")) { settings_reset(); return; }
    if(equals(cmd,"settings")) {
        if(settings_load_error)
            serial_write("settings store unreadable; set and unset are disabled until reboot or settings reset\n");
        for(unsigned k=0;k<SETTINGS_KEYS;k++) {
            const setting_def *d=setting_def_of(k);
            unsigned from;
            char v[SETTINGS_VALUE];
            setting_format(k,setting_get(&gk_settings,k,SETTINGS_SYSTEM,&from),v);
            serial_write("setting "); serial_write(d->name); serial_write("="); serial_write(v);
            serial_write(from==SETTINGS_SYSTEM?" level=system":" level=default");
            serial_write(" -- "); serial_write(d->description); serial_write("\n");
        }
        return;
    }
    char name[48];
    const char *p=cmd+(prefix(cmd,"set ")?4:6);
    unsigned n=0;
    while(*p && *p!=' ' && n<sizeof(name)-1) name[n++]=*p++;
    name[n]=0;
    const int key=setting_find(name);
    if(key<0) { serial_write("unknown setting "); serial_write(name); serial_write("\n"); return; }
    if(prefix(cmd,"set ")) {
        if(*p!=' ' || !p[1]) { serial_write("usage: set KEY VALUE\n"); return; }
        (void)setting_change((unsigned)key,p+1);
    } else if(*p) serial_write("usage: unset KEY\n");
    else (void)setting_change((unsigned)key,0);
}
/* Persisted log: newest whole lines, bounded. A save appends entries not
   yet saved this boot; the controller fences it like other maintenance. */
enum { LOG_SAVE_BYTES=64*1024, LOG_SHOW=20 };
#define LOG_PATH "/system/log"
static char log_old[LOG_SAVE_BYTES], log_new[LOG_SAVE_BYTES];
static uint64_t log_saved_through;
static unsigned log_count(const char *s,unsigned fallback) {
    if(!*s) return fallback;
    unsigned n=0;
    while(*s>='0' && *s<='9' && n<100000) n=n*10+(unsigned)(*s++-'0');
    return *s || !n?0:n;
}
static size_t log_read_saved(efs_rc *rc) {
    efs_info info;
    size_t got=0;
    *rc=efs_stat(&fs,0,0,LOG_PATH,&info);
    if(*rc==EFS_MISSING) { *rc=EFS_OK; return 0; }
    if(*rc) return 0;
    if(info.kind!=EFS_FILE) { *rc=EFS_FORMAT; return 0; }
    /* Never more than the bound; a longer file keeps only its tail. */
    const uint64_t from=info.size>LOG_SAVE_BYTES?info.size-LOG_SAVE_BYTES:0;
    *rc=efs_read(&fs,0,LOG_PATH,from,log_old,(size_t)(info.size-from),&got);
    return *rc?0:got;
}
static void log_show(const char *arg) {
    const unsigned want=log_count(arg,LOG_SHOW);
    if(!want) { serial_write("usage: log [N]\n"); return; }
    uint64_t seq=klog.next>want?klog.next-want:1;
    if(seq<log_first(&klog)) seq=log_first(&klog);
    char text[LOG_TEXT+256]; /* fixed fields, subsystem.level and a cut mark */
    for(;seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        const size_t n=e?log_format(e,klog_boot,text,sizeof(text)-1):0;
        if(!n) continue;
        text[n]=0;
        serial_write(text);
    }
    serial_write("log end next="); serial_dec(klog.next,1);
    serial_write(" first="); serial_dec(log_first(&klog),1); serial_write("\n");
}
static void log_save(void) {
    const char *why=0;
    efs_rc rc=EFS_OK;
    size_t old=0, n=0;
    uint64_t last=log_saved_through;
    const size_t bound=setting_get(&gk_settings,SET_LOG_SAVE_BYTES,SETTINGS_SYSTEM,0);
    if((why=maintenance_fenced())) {}
    else if((old=log_read_saved(&rc)),rc) why="unreadable";
    else if(!(n=log_persist(log_old,old,&klog,log_saved_through,klog_boot,log_new,
                            bound<sizeof(log_new)?bound:sizeof(log_new),&last))) why="empty";
    else why=system_publish(LOG_PATH,log_new,n,&rc);
    KLOG_BEGIN(LOG_LOG,why?LOG_WARN:LOG_INFO);
    if(why) {
        serial_write("EIDOLON_LOG_SAVE_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        serial_write("EIDOLON_LOG_SAVED through="); serial_dec(last,1);
        serial_write(" bytes="); serial_dec(n,1);
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        log_saved_through=last;
    }
    KLOG_END();
}
static void log_saved(const char *arg) {
    const unsigned want=log_count(arg,LOG_SHOW);
    if(!want) { serial_write("usage: log saved [N]\n"); return; }
    efs_rc rc;
    const size_t n=log_read_saved(&rc);
    if(rc) { serial_write("log saved unreadable rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); return; }
    size_t at=n;
    unsigned lines=0;
    for(;at;--at) /* start of the last `want` lines */
        if(log_old[at-1]=='\n' && at!=n && ++lines==want) break;
    char one[2]={0,0};
    for(;at<n;at++) { one[0]=log_old[at]; serial_write(one); }
    serial_write("log saved end bytes="); serial_dec(n,1); serial_write("\n");
}
static void log_command(const char *cmd) {
    if(equals(cmd,"log save")) log_save();
    else if(equals(cmd,"log saved")) log_saved("");
    else if(prefix(cmd,"log saved ")) log_saved(cmd+10);
    else if(equals(cmd,"log autosave on") || equals(cmd,"log autosave off")) {
        if(setting_change(SET_LOG_AUTOSAVE,equals(cmd,"log autosave on")?"on":"off"))
            serial_write(equals(cmd,"log autosave on")?"log autosave on (saved before reboot)\n":
                                                        "log autosave off\n");
    }
    else if(equals(cmd,"log")) log_show("");
    else log_show(cmd+4);
}
static void keyboard_command(const char *arg) {
    if(*arg && !equals(arg,"uk") && !equals(arg,"us")) {
        serial_write("usage: keyboard layout uk|us\n");
        return;
    }
    if(*arg && !setting_change(SET_KEYBOARD_LAYOUT,arg)) return;
    KLOG_BEGIN(LOG_KEYBOARD,LOG_INFO);
    serial_write("keyboard layout="); serial_write(kbd_layout_name(console_layout()));
    serial_write(console_state()->keyboard==CK_READY?" ps2=ready":" ps2=unavailable");
    serial_write(console_usb_keyboard()?" usb=ready\n":"\n");
    KLOG_END();
}
static void identity_command(const char *path) {
    efs_oid id;
    const efs_rc rc=efs_identity(&fs,0,0,path,&id);
    serial_write("identity "); serial_write(path);
    if(rc) { serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); }
    else { serial_write(" "); oid_write(&id); }
    serial_write("\n");
}
#else
#define NATIVE_HELP ""
#endif
/* The controller's `commit`: publish the worker's sealed draft and end its
   storage session. A worker's in-shell publish request reaches the same code
   only after the person at the console approves it. */
static void controller_commit(void) {
#ifdef EIDOLON_NATIVE_BROKER_FS
    KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
    native_fs_command("commit");
    KLOG_END();
#else
    int rc=worker_sandbox.tx.value && worker_sandbox.sealed?es_publish(&svc,worker_sandbox.owner,worker_sandbox.tx,0,0):ES_DENIED;
    KLOG_BEGIN(LOG_STORAGE,rc?LOG_WARN:LOG_INFO);
    if(rc) { serial_write("EIDOLON_GUEST_NOT_PUBLISHED rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); }
    else { serial_write("EIDOLON_GUEST_PUBLISHED generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n"); }
    KLOG_END();
    sandbox_discard(&worker_sandbox);
#endif
}
void efs_fixture(efs_device d,const uint8_t id[16]) {
#ifdef EIDOLON_GUEST_NATIVE
    native_time_boot();
#endif
#ifdef EIDOLON_NATIVE_BROKER
    if(!platform() || !b_service_start(&fs,d,id)) {
#else
    if(efs_mount_expected(&fs,d,id) || !platform()) {
#endif
        serial_write("EIDOLON_GUEST_SETUP_FAIL\n"); eidolon_park();
    }
#ifdef EIDOLON_GUEST_NATIVE
    /* Settings first, so the log.console level applies to the routing report. */
    settings_boot();
    crash_boot();
    irq_boot();
#endif
#if defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_NATIVE_BROKER)
    gk_bind_storage(&fs);
#endif
    es_bind(&svc,&fs);
#ifdef EIDOLON_AP_EXEC
    core_pools.usable=ap_pool_mask();
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    serial_write("EIDOLON_NATIVE_STORAGE brokered receipts=rolling-64\n");
#elif defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_NATIVE_BROKER)
    serial_write("EIDOLON_NATIVE_STORAGE direct no-broker-receipts\n");
#endif
    serial_write("EIDOLON_GUEST_READY x64 serial controller\n");
    while(1) {
#ifdef EIDOLON_AP_EXEC
        (void)background_tick();
#endif
        char cmd[GU_LINE_BYTES];
        unsigned n=line(cmd,sizeof(cmd),console_echo,0,"eidolon> ");
        if(n==GU_LINE_BYTES) { serial_write("line too long\n"); continue; }
        if(n>=sizeof(cmd)) continue;
#ifdef EIDOLON_GUEST_NATIVE
        klog_command=0;
        if(*cmd) {
            /* Commands, not their output, go to the log; output that
               matters is logged where it is printed. */
            KLOG_BEGIN(LOG_CONSOLE,LOG_DEBUG);
            const uint8_t *c=(const uint8_t *)cmd;
            for(const char *p="command ";*p;p++) log_byte(&klog,(uint8_t)*p);
            while(*c) log_byte(&klog,*c++);
            log_byte(&klog,'\n');
            KLOG_END();
        }
        klog_command=1; /* what this command logs is its reply */
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        /* Package maintenance is still a controller operation. Fence it
           before touching storage, not around its nested health worker. */
        if((equals(cmd,"eid") || prefix(cmd,"eid ") || prefix(cmd,"install") || prefix(cmd,"activate") ||
            prefix(cmd,"remove ") || prefix(cmd,"recode ") || prefix(cmd,"object-") ||
            equals(cmd,"pkg list") || prefix(cmd,"pkg show ") || prefix(cmd,"pkg why ")) &&
           !b_service_fs_ready()) {
            serial_write("EIDOLON_NATIVE_FS_STORAGE fenced controller request\n");
            continue;
        }
#endif
        if(equals(cmd,"echo off") || equals(cmd,"echo on")) {
            console_echo=equals(cmd,"echo on");
            serial_write(console_echo?"console echo on\n":"console echo off\n");
        }
        else if(equals(cmd,"eid")) worker(0);
#ifdef EIDOLON_GUEST_NATIVE
        else if(prefix(cmd,"eid ")) sandbox_worker(cmd+4);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(prefix(cmd,"eid-cap ")) native_cap_worker(cmd+8,0);
        else if(prefix(cmd,"eid-cap-rw ")) native_cap_worker(cmd+11,1);
        else if(prefix(cmd,"eid-cap-dir ")) native_dir_worker(cmd+12,0);
        else if(prefix(cmd,"eid-workspace ")) native_dir_worker(cmd+14,1);
        else if(prefix(cmd,"workspace ")) workspace_command(cmd);
#endif
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"fs-workspace-lost-prepare") || equals(cmd,"fs-workspace-lost-select") ||
                equals(cmd,"fs-workspace-park-prepare") || equals(cmd,"fs-workspace-park-select")) {
            ws_test_park=prefix(cmd,"fs-workspace-park-");
            ws_test_fence=(equals(cmd,"fs-workspace-lost-prepare") ||
                           equals(cmd,"fs-workspace-park-prepare"))?1:2;
            serial_write("EIDOLON_WORKSPACE_FIXTURE armed save/drop fence\n");
        }
        else if(equals(cmd,"fs-dir-test-rebind")) {
            /* Independently publish a replacement binding while the trusted
               controller is retaining a sealed, memory-only directory log. */
            int rc=!worker_sandbox.dir_draft.sealed || !b_service_fs_ready()?EFS_STATE:efs_begin(&fs,"/");
            if(!rc) {
                rc=efs_rename(&fs,"/work/project","/work/retired");
                if(!rc) rc=efs_create(&fs,"/work/project",EFS_DIR);
                if(!rc) rc=efs_commit(&fs,0,0);
                efs_discard(&fs);
            }
            serial_write(rc?"EIDOLON_NATIVE_FS_FIXTURE directory rebind refused\n":
                            "EIDOLON_NATIVE_FS_FIXTURE directory rebound\n");
        }
        else if(equals(cmd,"fs-broker-test-bad")) b_service_fixture_swap(3);
        else if(equals(cmd,"fs-broker-test-good")) b_service_fixture_swap(2);
        else if(equals(cmd,"fs-cap-test-rebind")) {
            /* Test image only. Publish a separate namespace generation so
               receipt replay is tested against a genuinely changed binding. */
            int rc=worker_draft_pending(&worker_sandbox) || !b_service_fs_ready()?EFS_STATE:efs_begin(&fs,"/");
            if(!rc) {
                rc=efs_rename(&fs,"/work/start","/work/moved");
                if(!rc) rc=efs_create(&fs,"/work/start",EFS_FILE);
                if(!rc) rc=efs_replace(&fs,"/work/start","replacement",11);
                if(!rc) rc=efs_commit(&fs,0,0);
                efs_discard(&fs);
            }
            serial_write(rc?"EIDOLON_NATIVE_FS_FIXTURE rebind refused\n":"EIDOLON_NATIVE_FS_FIXTURE rebound\n");
        } else if(equals(cmd,"fs-cut-after")) {
            fs_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after write\n");
        } else if(equals(cmd,"fs-cap-cut-after")) {
            fs_cap_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after capability read\n");
        } else if(equals(cmd,"fs-package-cut-after")) {
            fs_package_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after package read\n");
        } else if(equals(cmd,"fs-commit-cut-before")) {
            fs_commit_cut=B_BEFORE; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed before publication\n");
        } else if(equals(cmd,"fs-commit-cut-after")) {
            fs_commit_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after commit\n");
        }
#endif
#ifndef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"journal-fixture-lose-root")) {
            b_service_fixture_lose_root();
            serial_write("EIDOLON_JOURNAL_FIXTURE armed remount\n");
        }
#endif
        else if(equals(cmd,"journal-cut-after")) {
            broker_cut=B_AFTER; serial_write("EIDOLON_JOURNAL_FIXTURE armed after publication\n");
        } else if(equals(cmd,"journal-cut-before")) {
            broker_cut=B_BEFORE; serial_write("EIDOLON_JOURNAL_FIXTURE armed before publication\n");
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        else if(equals(cmd,"pkg runtime")) {
            serial_write("EIDOLON_PKG_RUNTIME profile="); serial_write(package_profile()); serial_write("\n");
        }
        else if(equals(cmd,"pkg read-stats")) {
            serial_write("verified="); serial_hex(package_verified);
            serial_write(" continuation="); serial_hex(package_continued); serial_write("\n");
        }
        else if(equals(cmd,"pkg list")) package_query(0,PK_QUERY_LIST);
        else if(prefix(cmd,"pkg show ")) package_query(cmd+9,PK_QUERY_SHOW);
        else if(prefix(cmd,"pkg why ")) package_query(cmd+8,PK_QUERY_PINS);
        else if(prefix(cmd,"install-checked-for ")) package_checked_for(cmd+20,0);
        else if(prefix(cmd,"activate-checked-for ")) package_checked_for(cmd+21,1);
        else if(prefix(cmd,"install-checked ")) package_command(cmd+16,0,0,1);
        else if(prefix(cmd,"activate-checked ")) package_command(cmd+17,0,1,1);
#ifdef EIDOLON_PKG_OBJECTS
        else if(prefix(cmd,"remove ")) package_retire(cmd+7);
#ifdef EIDOLON_PKG_RECODE
        else if(prefix(cmd,"recode ")) object_command(cmd+7,0,0);
        else if(prefix(cmd,"object-hold ")) object_command(cmd+12,1,0);
        else if(prefix(cmd,"object-check ")) object_command(cmd+13,2,0);
        else if(equals(cmd,"object-finish")) object_command(0,3,0);
        else if(equals(cmd,"object-drop")) object_command(0,4,0);
#if EIDOLON_PKG_TEST
        else if(prefix(cmd,"recode-cut ")) object_command(cmd+11,0,1);
#endif
#endif
#if defined(EIDOLON_PKG_CODECS) && EIDOLON_PKG_TEST
        else if(equals(cmd,"codecspin")) { codec_spin=1; serial_write("EIDOLON_CODEC_TIMER_ARMED\n"); }
#endif
#ifdef EIDOLON_PKG_RECODE
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install / activate NAME VERSION | remove NAME VERSION | recode SHA256 LABEL | object-hold / object-check SHA256 | object-finish | object-drop | install-checked-for / activate-checked-for PROFILE NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#else
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install / activate NAME VERSION | install-checked / activate-checked NAME VERSION [CHECK] | remove NAME VERSION | install-checked-for / activate-checked-for PROFILE NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#endif
#endif
        else if(prefix(cmd,"install ")) package_command(cmd+8,0,0,0);
        else if(prefix(cmd,"activate ")) package_command(cmd+9,0,1,0);
#if EIDOLON_PKG_TEST
        else if(prefix(cmd,"installcut ")) package_command(cmd+11,1,0,0);
        else if(prefix(cmd,"install-checked-cut ")) package_command(cmd+20,1,0,1);
#endif
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install NAME VERSION | activate NAME VERSION | install-checked / activate-checked NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#else
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | generation" NATIVE_HELP " | reboot\n");
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"commit")) controller_commit();
        else if(equals(cmd,"lineage") || prefix(cmd,"commit ") || prefix(cmd,"receipt ")) {
            KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
            native_fs_command(cmd);
            KLOG_END();
        }
#else
        else if(equals(cmd,"commit")) controller_commit();
#endif
#ifdef EIDOLON_GUEST_NATIVE
        else if(equals(cmd,"time")) time_report("time ");
        else if(equals(cmd,"entropy")) entropy_command();
        else if(equals(cmd,"namespace enable")) {
            KLOG_BEGIN(LOG_STORAGE,LOG_INFO); namespace_enable(); KLOG_END();
        }
        else if(equals(cmd,"timestamps enable")) {
            KLOG_BEGIN(LOG_STORAGE,LOG_INFO); timestamps_enable(); KLOG_END();
        }
        else if(prefix(cmd,"stat ")) stat_command(cmd+5);
        else if(equals(cmd,"ls")) list_command("/work",0);
        else if(equals(cmd,"ls --ids")) list_command("/work",1);
        else if(prefix(cmd,"ls --ids ")) list_command(cmd+9,1);
        else if(prefix(cmd,"ls ")) list_command(cmd+3,0);
        else if(equals(cmd,"find")) find_command("");
        else if(prefix(cmd,"find ")) find_command(cmd+5);
        else if(equals(cmd,"elf check")) serial_write("usage: elf check /work/PATH\n");
        else if(prefix(cmd,"elf check ")) elf_check_command(cmd+10);
#ifdef EIDOLON_LAUNCH_RESIDENT
        else if(equals(cmd,"run")) launch_usage();
        else if(prefix(cmd,"run ")) run_command(cmd+4,0);
#ifdef EIDOLON_BUILD_HANDOFF
        else if(equals(cmd,"handoff") || prefix(cmd,"handoff ")) handoff_command(cmd+7);
#endif
#ifdef EIDOLON_AP_EXEC
        else if(prefix(cmd,"start ")) run_command(cmd+6,1);
        else if(equals(cmd,"jobs")) background_list();
        else if(prefix(cmd,"pool ")) pool_command(cmd+5);
#ifdef EIDOLON_AP_EXEC_TEST
        else if(prefix(cmd,"test-ap-stall ")) {
            uint64_t slot=0;
            const char *arg=cmd+14;
            if(pool_value(&arg,&slot) && !*arg && slot && slot<=ap_resident_count() &&
               !ap_slices[slot-1].offline && !ap_slices[slot-1].owner) {
                stall_test_slot=(unsigned)slot;
                serial_write("EIDOLON_AP_STALL_ARMED\n");
            } else serial_write("EIDOLON_AP_STALL_REFUSED\n");
        }
#endif
        else if(prefix(cmd,"end ")) background_end(cmd+4);
        else if(prefix(cmd,"revoke ")) background_revoke(cmd+7);
        else if(prefix(cmd,"input ")) background_input(cmd+6,0);
        else if(prefix(cmd,"key ")) background_input(cmd+4,1);
#endif
        else if(equals(cmd,"launch receipts")) launch_receipts_command();
#if EIDOLON_LAUNCH_TEST
        else if(equals(cmd,"launch-cut-rebind")) {
            launch_fixture_rebind=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed rebind after check\n");
        }
        else if(equals(cmd,"launch-cut-read")) {
            launch_fixture_payload_fail=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed segment read failure\n");
        }
        else if(equals(cmd,"launch-cut-dir-replace")) {
            launch_fixture_dir_replace=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed replace after directory open\n");
        }
        else if(equals(cmd,"launch-cut-dir-move")) {
            launch_fixture_dir_move=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed move of the granted directory\n");
        }
#endif
#endif
        else if(prefix(cmd,"identity ")) identity_command(cmd+9);
        else if(equals(cmd,"log") || prefix(cmd,"log ")) log_command(cmd);
        else if(equals(cmd,"interrupts")) interrupts_command();
        else if(equals(cmd,"storage")) storage_command();
        else if(equals(cmd,"memory")) memory_command();
        else if(equals(cmd,"crash") || prefix(cmd,"crash ")) crash_command(cmd);
        else if(equals(cmd,"settings") || equals(cmd,"settings reset") || prefix(cmd,"settings sandbox ") || prefix(cmd,"set ") || prefix(cmd,"unset "))
            settings_command(cmd);
        else if(equals(cmd,"keyboard layout")) keyboard_command("");
        else if(prefix(cmd,"keyboard layout ")) keyboard_command(cmd+16);
#endif
        else if(equals(cmd,"discard")) { sandbox_discard(&worker_sandbox); serial_write("draft discarded\n"); }
        else if(equals(cmd,"generation")) {
            serial_write("generation "); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        } else if(equals(cmd,"reboot")) {
            sandbox_discard(&worker_sandbox);
#ifdef EIDOLON_GUEST_NATIVE
            if(setting_get(&gk_settings,SET_LOG_AUTOSAVE,SETTINGS_SYSTEM,0)) {
                log_text(&klog,LOG_KERNEL,LOG_INFO,"reboot requested");
                log_save();
            }
#endif
            x86_out8(0xcf9,6); eidolon_park();
        }
        else if(*cmd) serial_write("unknown command\n");
    }
}

#endif /* EIDOLON_BROKER */
