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
/* Ring 3 names paths of up to EI_PATH bytes; the filesystem holds longer. */
_Static_assert((int)EI_PATH<=(int)EFS_PATH,"directory operand bounds");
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
#include "kernel_limits.inc"
struct vcpu_profile;
typedef struct {
    unsigned active;
#ifdef EIDOLON_MODEL_LINK
    unsigned model_requests, model_wait_seconds;
    uint64_t model_next;
#endif
#ifdef EIDOLON_HOST_TOOLS
    unsigned tool_kind;
#endif
#ifdef EIDOLON_BUILD_HANDOFF
    unsigned handoff_mode;
#endif
#ifdef EIDOLON_CONVERSATION
    uint8_t conversation_author[16];
#endif
#ifdef EIDOLON_RESTORE_POINTS
    char publish_profile[SETTINGS_SANDBOX_NAME+1], publish_path[EFS_PATH];
    uint64_t publish_conversation;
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
    uint64_t policy_revision, time_ms, memory_bytes, granted, deadline_ns;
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
    uint64_t job_start_count;
    uint64_t resident_epoch, resident_periods, resident_calls, resident_faults, resident_since_ns;
    unsigned resident_ticks, resident_peak;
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
    unsigned record; /* replay R1: the recorder's slot plus one, or 0 */
    uint64_t fault_address; /* the page-fault address of a trap end */
    /* Request and output budgets are rates: each accounting period renews
       call_count and output_budget (launch_window). A write past the
       share is made and repaid from the next period (output_debt). */
    uint64_t window_epoch, throttled;
    unsigned calls_rate, output_rate, output_debt, window_wait;
    gu_guard guard; /* replay R4: the image's class, from its file */
    /* Instructions the policy answered or ended, by mechanism (index
       MECH_*): how a test knows which path ran (R4.3). */
    unsigned mediated[4];
    /* Replay R4.4: instructions stepped (run alone), and the pages that
       took the most, for EIDOLON_STEP_PROFILE (where stepping costs). */
    uint64_t stepped;
    struct { uint64_t page, count; } step_pages[8];
    /* Stops of a stepped image where a stepped page was executable. */
    unsigned step_unsealed;
    unsigned step_dr6_lost; /* step traps taken without DR6.BS (step_after) */
#ifdef EIDOLON_STEP_INJECT_UNSEALED
    unsigned step_injected; /* fault injection: the lost revoke happened */
#endif
    /* Replay R4.4: the launch's CPU mode (a GU_MEDIATE_ value, run --cpu). */
    unsigned cpu_mode;
    /* R4.2: what cpuid answers it; null is the boot's native-derived profile. */
    const struct vcpu_profile *profile;
} launch_state;
#endif
typedef struct {
    ei_reply reply;
    uint64_t owner;
    es_transaction tx;
    int sealed, output_mid_line;
    unsigned call_count, output_budget, thread_cursor;
    uint64_t cpu_ticks;
    uint64_t thread_serial; /* threads this sandbox has started (replay F6) */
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
#ifdef EIDOLON_RESTORE_POINTS
        char publish_path[EFS_PATH];
#endif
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
#ifdef EIDOLON_NATIVE_BROKER_FS
/* Workbench U5: the foreground sandbox's file draft may grow past one
   mailbox (EI_DATA) by appending (GU_WRITE_APPEND), up to what one EFS
   transaction can publish beside the receipt ledger: EFS_RAM_PAGES less
   NF_LEDGER_PAGES blocks (248 KiB). Only the foreground sandbox can hold a
   write grant (write-needs-foreground-launch), so one buffer serves;
   other sandboxes keep their drafts inline. */
static uint8_t worker_draft_bytes[(EFS_RAM_PAGES-NF_LEDGER_PAGES)*EFS_BLOCK];
static uint8_t *draft_data(gu_sandbox *s) {
    return s==&worker_sandbox?worker_draft_bytes:s->file_draft.data;
}
static unsigned draft_capacity(const gu_sandbox *s) {
    return s==&worker_sandbox?(unsigned)sizeof(worker_draft_bytes):EI_DATA;
}
#endif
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
/* A local APIC timer interrupt taken while the count it was armed with
   has not run out is stale: a tick from an earlier one-shot, delivered
   after this one was armed. Under KVM (first run, 23 December 2026, AMD
   host) one reached the broker's first probe at its entry and was taken
   as the probe's expiry, so boot stopped at EIDOLON_GUEST_SETUP_FAIL.
   A runner that sees vector 64 with a nonzero current count takes it as
   stale: it acknowledges it and resumes with the count left, at most
   TIMER_STALE_MAX times per run. The first few are reported, with the
   timer's IRR and ISR bits as they were before arming, so the source can
   be found. */
enum { TIMER_STALE_MAX=8 };
static unsigned timer_stale_seen;
__attribute__((unused)) static int timer_stale(const char *site,unsigned current,unsigned armed,unsigned armed_read,
                       unsigned before) {
    if(!current) return 0;
    if(timer_stale_seen++<4) {
        serial_write("EIDOLON_TIMER_STALE site="); serial_write(site);
        serial_write(" armed="); serial_hex(armed);
        serial_write(" armed-read="); serial_hex(armed_read);
        serial_write(" current="); serial_hex(current);
        serial_write(" irr-before="); serial_hex(before&1);
        serial_write(" isr-before="); serial_hex(before>>1&1);
        serial_write(" seen="); serial_hex(timer_stale_seen);
        serial_write("\n");
    }
    return 1;
}
/* The timer vector's IRR (bit 0) and ISR (bit 1) bits: vector 64 is bit 0
   of the third 32-bit word of each. */
__attribute__((unused)) static unsigned timer_pending_bits(void) {
    return (apic[0x220/4]&1)|(apic[0x120/4]&1)<<1;
}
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
    _Alignas(64) uint8_t fx[GU_FX_BYTES];
    uint64_t fs_base;
    /* Data-segment selectors as the thread left them: restored on resume,
       so a selector never passes from one thread to another. */
    uint16_t ds, es, fs, gs;
    /* Counter readings (rdtsc, rdtscp) without the clock grant. */
    uint64_t tsc_reads;
    unsigned slice_ticks;
#ifdef EIDOLON_LAUNCH_RESIDENT
    uint64_t waiting_for, wait_until;
#endif
#ifdef EIDOLON_RT_DEMAND
    gu_mail *mail_snapshot;
    unsigned mail_pending, mail_index;
    /* DR6 as a debug exception left it (replay R4's guard). */
    uint64_t guard_dr6;
    /* The last stop was ring-3 cpuid faulting (replay R4.3). */
    unsigned cpuid_stop;
    /* Replay R4.4, page stepping (kernel_instruction_policy.inc): the
       thread is stepping; the instruction step_before let run (step_ran,
       at step_rip, with the program's TF step_tf); the pages granted for
       it; one to emulate (step_kind) or to run natively (step_native). */
    unsigned stepping, step_ran, step_tf, step_kind, step_native, step_granted_n, step_int1;
    uint64_t step_rip, step_granted[3];
#ifdef EIDOLON_AP_EXEC
    worker_slice ap_result;
    unsigned ap_ready, input_op;
    uint64_t input_until;
#ifdef EIDOLON_CONVERSATION
    uint64_t conversation_poll_until;
#endif
#ifdef EIDOLON_HOST_TOOLS
    uint64_t tool_poll_until;
#endif
#endif
#endif
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    struct frame saved_exception;
    uint64_t image_entry;
    unsigned handling;
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
    /* The open record of a recorded launch (kernel_record.inc). */
    struct frame rec_regs;
    uint8_t rec_state[32], rec_mail[16]; /* REC_STATE, REC_DIGEST */
    uint64_t rec_stamp;
    unsigned rec_open;
#endif
#ifdef EIDOLON_REPLAY_CHECK
    /* The open call, for the invariant checker (kernel_replay_check.inc). */
    struct frame call_regs;
    uint8_t call_fx[GU_FX_BYTES];
    uint64_t call_fs_base, call_digest, call_skip_from, call_skip_to;
    uint16_t call_sel[4];
    unsigned call_open, call_pages, call_deferred;
#endif
} gu_thread;
_Static_assert(offsetof(gu_thread,regs)==0 && offsetof(gu_thread,fx)==192 &&
               offsetof(gu_thread,fs_base)==1024 && offsetof(gu_thread,ds)==1032 &&
               _Alignof(gu_thread)>=64,"thread trap ABI");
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
void gu_gp(void),gu_pf(void),gu_ud(void),gu_db(void),gu_default(void),gu_othererr(void),gu_sys(void),gu_irq(void),gu_spurious(void),
     gu_irq_keyboard(void),gu_irq_serial(void),gu_irq_nvme(void),gu_irq_hpet(void);
