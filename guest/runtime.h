#ifndef EID_GUEST_RUNTIME_H
#define EID_GUEST_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#include "launch.h"
#include "guest_abi.h"
struct frame {
    uint64_t rax,rbx,rcx,rdx,rbp,rsi,rdi,r8,r9,r10,r11,r12,r13,r14,r15;
    uint64_t vec,error,rip,cs,flags,rsp,ss;
};
/* A thread's vector state: the XSAVE standard form for x87, SSE and AVX
   (legacy area, header, YMM upper halves), or the FXSAVE area alone on a
   CPU without XSAVE. Zero with MXCSR 0x1f80 is the clean initial state. */
enum { GU_FX_BYTES=832 };
#define GU_RT_WINDOW_BASE UINT64_C(0x60000000)
/* The program range: the upper half of the sandbox's page directory for
   1 GiB to 2 GiB. Its page tables are taken when first needed. */
#define GU_RT_WINDOW_END UINT64_C(0x80000000)
#define GU_RT_IMAGE_MAX (4u*1024*1024)
#define GU_RUNTIME_STACK (1024u*1024)
#define GU_ANON_LOW UINT64_C(0x60800000)
#define GU_NATIVE_VM_BYTES (4u*1024*1024)
#define GU_NATIVE_CC_BYTES (16u*1024*1024)
#define GU_ANON_HIGH UINT64_C(0x62000000)
/* The embedded Luau worker's two arenas end here; its per-input map
   budget covers them. Stored programs may map anywhere in
   [GU_ANON_LOW, GU_RT_WINDOW_END) that is not already mapped. */
#define GU_ANON_HIGH_END (GU_ANON_HIGH+GU_NATIVE_CC_BYTES)
#define GU_PERSONALITY_CODE UINT64_C(0x100320000)
#define GU_PERSONALITY_EVENT UINT64_C(0x100324000)
#define GU_PERSONALITY_STACK UINT64_C(0x100326000)
#define GU_PERSONALITY_STACK_BYTES (4u*4096)
enum { GU_VM_QUERY=32, GU_VM_MAP, GU_VM_UNMAP, GU_VM_READONLY, GU_VM_TLS,
       GU_EVENT_DONE, GU_EVENT_REFUSE, GU_EVENT_EXIT, GU_EVENT_LAUNCH };
enum { GU_PERM_WRITE=1, GU_PERM_EXEC=2 };
#define GU_NATIVE_MAP_BATCH (2u*1024*1024)
#define GU_NATIVE_MAP_BUDGET (GU_ANON_HIGH_END-GU_ANON_LOW)
typedef struct { uint64_t entry,phdr,phentsize,phnum,stack_top; } gu_image_start;
/* File admission is distinct from the virtual image window. A successful
   inspection describes a layout, not authority to execute its bytes. */
#define GU_RT_STATIC_ELF_FILE_MAX (4u*1024*1024)
/* mapped_pages hold file bytes and count against the image limit;
   static_pages are zero-filled statics, mapped as anonymous memory and
   charged to the memory budget. */
typedef struct {
    uint64_t entry,phdr;
    unsigned load_segments,mapped_pages,static_pages;
} gu_static_elf_info;
/* Inspect an immutable byte span without mapping or running it. On refusal,
   leave the caller's result unchanged. */
/* Reads must copy exactly n bytes or fail; use one immutable source for
   the whole call. No payload reads, mappings or admission decision. */
typedef int (*gu_elf_read)(void *,uint64_t,void *,size_t);
typedef enum { GU_ELF_INVALID, GU_ELF_IO, GU_ELF_OK } gu_elf_check;
gu_elf_check gu_rt_inspect_static_read(gu_elf_read,void *,size_t,gu_static_elf_info *);
int gu_rt_inspect_static(const uint8_t *,size_t,gu_static_elf_info *);
enum { GU_EVENT_STARTUP=1, GU_EVENT_EXCEPTION=2 };
typedef struct {
    struct frame trapped;
    uint64_t kind,value,next,clobber0,clobber1;
    gu_image_start image;
} gu_event;
/* Replay R4. A stored image is clean (no instruction that reads the
   machine), guarded (at most GU_GUARD_SLOTS starts) or overflow (more).
   That is discovery. The mechanism is separate: a guarded image's starts
   can be debug-register breakpoints; any image with starts can instead be
   stepped (R4.4): every page holding a start is mapped without execute
   permission, and a thread that fetches from one is stepped through it,
   one decoded instruction at a time. pages marks those pages, by
   (address - window base) / 4096; stepped is 1 when they are so mapped. */
enum { GU_GUARD_CLEAN, GU_GUARD_GUARDED, GU_GUARD_OVERFLOW, GU_GUARD_SLOTS=4,
       GU_GUARD_PAGE_WORDS=GU_RT_IMAGE_MAX/4096/64 };
/* gu_address_space.step_request: which images are stepped. NONE runs an
   overflow image unmediated (an unrecorded launch: stepping a large image
   costs a trap per instruction on its marked pages); OVERFLOW steps it (a
   recorded launch); ALL steps a guarded image too (run --step, replay). */
enum { GU_STEP_NONE, GU_STEP_OVERFLOW, GU_STEP_ALL };
typedef struct {
    unsigned klass, count; /* count stops at GU_GUARD_SLOTS+1 */
    uint64_t start[GU_GUARD_SLOTS];
    uint64_t pages[GU_GUARD_PAGE_WORDS];
    unsigned stepped;
} gu_guard;
#ifdef EIDOLON_RT_DEMAND
#include "frame_pool.h"
enum { GU_RT_LEAVES=(unsigned)((GU_RT_WINDOW_END-GU_RT_WINDOW_BASE)>>21),
       GU_RT_BACKING_PAGES=(GU_NATIVE_VM_BYTES+GU_NATIVE_CC_BYTES)/4096,
       GU_RT_RESERVATION_WORDS=(GU_RT_WINDOW_END-GU_RT_WINDOW_BASE)/4096/32,
       GU_RT_EAGER_LEAVES=GU_RT_IMAGE_MAX/(2*1024*1024) };
/* A page's lease is not copied here: it is rebuilt from the page-table
   entry and the pool's own record, and checked against the owner. */
typedef struct {
    fp_lease batch[GU_NATIVE_MAP_BATCH/4096];
    fp_lease image_leases[FP_NATIVE_FIXED_FRAMES+GU_RT_EAGER_LEAVES];
    fp_lease thread_leases[GU_EXTRA_THREADS][GU_THREAD_MAIL_PAGES+GU_THREAD_STACK_PAGES];
    uint64_t *window_pd, *stack_pt, *root_pt;
    unsigned leaf_tables;
    uint8_t *mail_frames[FP_NATIVE_MAIL_FRAMES];
    unsigned control_frames, stack_pages, image_pages;
    uint64_t image_virtual[FP_NATIVE_IMAGE_FRAMES];
    uint64_t active_owner;
    unsigned live_pages, peak_pages, reserved_pages, demand;
    uint64_t virtual_pages[GU_RT_RESERVATION_WORDS];
    uint32_t spans_touched;
    /* Replay R4: the stored image's instruction starts that need the guard. */
    gu_guard guard;
    /* Replay R4.4: a GU_STEP_ value, set before preparing. */
    unsigned step_request;
} gu_address_space;
#define GU_RT_PARAMS gu_address_space *space,
#else
#define GU_RT_PARAMS
#endif
/* Load a bounded included ELF and build a userspace startup stack. */
#ifdef EIDOLON_RT_DEMAND
int gu_rt_prepare(GU_RT_PARAMS const uint8_t *,size_t,gu_image_start *);
#else
int gu_rt_prepare(GU_RT_PARAMS const uint8_t *,size_t,uint64_t [512],uint64_t [512],uint8_t *,gu_image_start *);
#endif
enum { GU_PREPARE_OK, GU_PREPARE_PLAN, GU_PREPARE_MEMORY, GU_PREPARE_IO };
#ifdef EIDOLON_RT_DEMAND
int gu_rt_prepare_read(GU_RT_PARAMS gu_elf_read,void *,size_t,gu_image_start *,
                       uint64_t parent,unsigned pages,unsigned total_budget);
#else
int gu_rt_prepare_read(GU_RT_PARAMS gu_elf_read,void *,size_t,uint64_t [512],uint64_t [512],uint8_t *,gu_image_start *);
#endif
typedef struct {
    const char *const *args;
    unsigned argc;
    uint64_t time_ms, memory_bytes;
    const gu_cap *caps;
    unsigned ncaps;
} gu_startup_spec;
uint64_t gu_rt_startup(GU_RT_PARAMS const gu_startup_spec *,gu_image_start *);
int gu_rt_span(GU_RT_PARAMS uint64_t,uint64_t,unsigned);
#ifdef EIDOLON_RT_DEMAND
/* Replay R4: classify a stored image for the guard from its file. */
gu_elf_check gu_rt_guard_read(gu_elf_read,void *,size_t,gu_guard *);
/* Replay R4.3: set once at boot when ring-3 cpuid faults; the scan then
   leaves cpuid out of the starts the debug registers must cover. */
extern unsigned gu_rt_cpuid_faults;
#ifdef EIDOLON_RT_DEMAND
/* Replay R4.4. 1 if v is on a page holding a start, mapped without
   execute permission because the image is stepped. */
int gu_rt_step_page(const gu_address_space *,uint64_t v);
/* Grant or take back execute permission on a stepped page; 1 if v is one. */
int gu_rt_step_grant(gu_address_space *,uint64_t v,int on);
/* 1 if every stepped page is mapped without execute permission. */
int gu_rt_step_sealed(const gu_address_space *);
/* The kernel's view of n bytes at v, which must lie on one page, mapped
   for the user (and writable if w); 0 if not. Code pages count as
   executable whether or not they are stepped. */
uint8_t *gu_rt_user_bytes(gu_address_space *,uint64_t v,uint64_t n,int w);
/* gu_rt_span for code: GU_PERM_EXEC counts stepped pages as executable. */
int gu_rt_code_span(gu_address_space *,uint64_t v,uint64_t n);
#endif
#endif
int gu_rt_pages(GU_RT_PARAMS unsigned,uint64_t,uint64_t);
#ifdef EIDOLON_RT_DEMAND
unsigned gu_rt_image_frames(gu_address_space *);
unsigned gu_rt_stack_frames(gu_address_space *);
unsigned gu_rt_control_frames(gu_address_space *);
uint64_t gu_rt_cr3(gu_address_space *);
void gu_rt_mail_copy(GU_RT_PARAMS unsigned thread_index,void *,unsigned write);
uint64_t gu_rt_thread_create(gu_address_space *,unsigned);
void gu_rt_thread_release(gu_address_space *,unsigned);
unsigned gu_rt_thread_frames(const gu_address_space *);
uint64_t gu_rt_backing_owner(gu_address_space *);
void gu_rt_backing_reclaim(gu_address_space *);
void gu_rt_backing_stats(GU_RT_PARAMS unsigned *,unsigned *,uint32_t *);
enum { GU_RT_FAULT_UNHANDLED, GU_RT_FAULT_RETRY, GU_RT_FAULT_OOM };
unsigned gu_rt_fault(gu_address_space *,uint64_t,uint64_t);
#endif
#endif
