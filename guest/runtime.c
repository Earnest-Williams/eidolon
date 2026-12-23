#include "runtime.h"
#include "guest_abi.h"
#include "byte_ops.h"
#ifdef EIDOLON_RT_DEMAND
#include "frame_seed.h"
#define RT_SPACE space,
#define RT_BUDGET_PARAMS ,uint64_t parent,unsigned pages,unsigned total_budget
#else
#define RT_SPACE
#define RT_BUDGET_PARAMS
#endif

enum { PAGE=4096, P=1, RW=2, US=4, LARGE=128, ELF_MAX=GU_RT_IMAGE_MAX,
       LOW_BYTES=24*1024*1024, HIGH_BYTES=16*1024*1024 };
#define NX (UINT64_C(1)<<63)
#define PAGE_ADDR UINT64_C(0x000ffffffffff000)
#define ELF_BASE GU_RT_WINDOW_BASE
#define ANON_LOW GU_ANON_LOW
#define ANON_HIGH GU_ANON_HIGH
#define USTACK_TOP (GU_STACK+GU_RUNTIME_STACK)
#ifdef EIDOLON_RT_DEMAND
/* Stored programs map anywhere in [ANON_LOW, ANON_END) not already mapped. */
#define ANON_END GU_RT_WINDOW_END
_Static_assert(ANON_LOW+LOW_BYTES==ANON_HIGH && ANON_HIGH+HIGH_BYTES==GU_ANON_HIGH_END &&
               GU_ANON_HIGH_END<=GU_RT_WINDOW_END && (ELF_BASE&((UINT64_C(1)<<30)-1))==UINT64_C(1)<<29 &&
               GU_RT_WINDOW_END==UINT64_C(1)<<31,"the program range is the upper half of one directory");
#else
/* Fixed resident arrays back the window; it keeps its 48 MiB. */
enum { PDIRS=24 };
#define ANON_END (ANON_HIGH+HIGH_BYTES)
_Static_assert(ANON_LOW+LOW_BYTES==ANON_HIGH && ANON_END==GU_ANON_HIGH_END && ELF_BASE+PDIRS*UINT64_C(2097152)==ANON_END,"runtime window bounds");
static _Alignas(PAGE) uint64_t pt[PDIRS][512];
static _Alignas(PAGE) uint8_t image[ELF_MAX];
static _Alignas(PAGE) uint8_t anon_low[LOW_BYTES], anon_high[HIGH_BYTES];
#endif
#ifdef EIDOLON_RT_DEMAND
enum { THREAD_FRAMES=GU_THREAD_MAIL_PAGES+GU_THREAD_STACK_PAGES, BACKING_PAGES=(GU_NATIVE_VM_BYTES+GU_NATIVE_CC_BYTES)/PAGE,
       ROOT=0, PDPT=1, LOW=2, UP=6, HIGH=7,
       CTRL_FRAMES=FP_NATIVE_TABLE_FRAMES+FP_NATIVE_MAIL_FRAMES,
       FIRST_PDE=(unsigned)((ELF_BASE>>21)&511), LEAVES=GU_RT_LEAVES,
       ANON_LEAVES=(unsigned)((ANON_END-ANON_LOW)>>21),
       ANON_PAGES=(unsigned)((ANON_END-ANON_LOW)/PAGE),
       VIRTUAL_NONE=0, VIRTUAL_RO, VIRTUAL_RW, VIRTUAL_RX };
_Static_assert(BACKING_PAGES==GU_RT_BACKING_PAGES && HIGH+1==FP_NATIVE_TABLE_FRAMES &&
               FIRST_PDE+LEAVES==512 && LEAVES==FP_NATIVE_LEAF_FRAMES,"worker paging allowance");
_Static_assert(FP_NATIVE_MAIL_FRAMES==2 && sizeof(gu_mail)<=FP_NATIVE_MAIL_FRAMES*PAGE &&
               (GU_MAIL>>21)==(GU_STACK>>21) && ((GU_MAIL>>12)&511)+FP_NATIVE_MAIL_FRAMES<=512,
               "worker mailbox mapping bounds");
_Static_assert(ELF_MAX/PAGE==FP_NATIVE_IMAGE_FRAMES,"image frame allowance");
_Static_assert(GU_RUNTIME_STACK/PAGE==FP_NATIVE_STACK_FRAMES,"stack frame allowance");
_Static_assert(((GU_STACK>>12)&511)+FP_NATIVE_STACK_FRAMES<=512,"stack within high page table");
_Static_assert(FP_NATIVE_FIXED_FRAMES+BACKING_PAGES+FP_NATIVE_LEAF_FRAMES+FRAME_SEED_RECOVERY_FRAMES+FRAME_SEED_NVME_FRAMES==FP_NATIVE_POOL_FRAMES,"full limits plus reserve");
#endif
#ifndef EIDOLON_RT_DEMAND
static uint8_t *stack_base;
#endif
static uint64_t align(uint64_t x) { return (x+PAGE-1)&~(uint64_t)(PAGE-1); }
static uint64_t le(const uint8_t *p,unsigned n) {
    uint64_t x=0; for(unsigned i=0;i<n;i++) x|=(uint64_t)p[i]<<(8*i); return x;
}
#ifdef EIDOLON_RT_DEMAND
/* The live lease of the frame a present entry names. Every frame a
   sandbox maps is one it holds: anything else is a resident fault. */
static fp_lease entry_lease(gu_address_space *space,fp_pool *p,uint64_t e) {
    unsigned index;
    fp_lease l;
    if(!(e&P) || (e&LARGE) || !space->active_owner ||
       !frame_seed_index(e&PAGE_ADDR,&index) || !fp_lease_at(p,index,space->active_owner,&l) ||
       (uintptr_t)fp_physical(p,index)!=(e&PAGE_ADDR)) eidolon_park();
    return l;
}
static unsigned virtual_page(const gu_address_space *space,uint64_t v) {
    if(v<ELF_BASE || v>=GU_RT_WINDOW_END) return VIRTUAL_NONE;
    const unsigned page=(unsigned)((v-ELF_BASE)/PAGE);
    return (unsigned)(space->virtual_pages[page/32]>>(2*(page%32)))&3;
}
static void virtual_set(gu_address_space *space,uint64_t v,unsigned kind) {
    const unsigned page=(unsigned)((v-ELF_BASE)/PAGE), shift=2*(page%32);
    uint64_t *word=&space->virtual_pages[page/32];
    *word=(*word&~(UINT64_C(3)<<shift))|((uint64_t)kind<<shift);
}
static uint64_t *leaf(gu_address_space *space,uint64_t v) {
    if(!space->window_pd || v<ELF_BASE || v>=GU_RT_WINDOW_END) return 0;
    const uint64_t e=space->window_pd[(v>>21)&511];
    return e&P?(uint64_t *)(uintptr_t)(e&PAGE_ADDR):0;
}
static uint64_t *leaf_install(gu_address_space *space,uint64_t v,fp_pool *p,fp_lease l) {
    uint64_t *t=(uint64_t *)(void *)fp_map(p,l);
    if(!t) eidolon_park();
    space->window_pd[(v>>21)&511]=(uintptr_t)t|P|RW|US;
    ++space->leaf_tables;
    return t;
}
/* Take the leaf table that maps v from the sandbox's own account. */
static uint64_t *leaf_take(gu_address_space *space,uint64_t v) {
    uint64_t *t=leaf(space,v);
    if(t || !space->window_pd || v<ELF_BASE || v>=GU_RT_WINDOW_END) return t;
    fp_pool *p=frame_seed_pool();
    fp_lease l;
    return fp_take(p,space->active_owner,&l)?leaf_install(space,v,p,l):0;
}
/* Give back the leaf table that maps v once nothing is mapped through
   it. Every leaf then holds a live page, so a launch never needs more
   leaves than its allowance, wherever it maps and unmaps. */
static void leaf_drop_empty(gu_address_space *space,uint64_t v) {
    const uint64_t *t=leaf(space,v);
    if(!t) return;
    for(unsigned i=0;i<512;i++) if(t[i]) return;
    fp_pool *p=frame_seed_pool();
    uint64_t *pde=&space->window_pd[(v>>21)&511];
    const fp_lease l=entry_lease(space,p,*pde);
    /* The worker is stopped and its CR3 is reloaded before it resumes. */
    *pde=0;
    __asm__ volatile("" ::: "memory");
    if(!space->leaf_tables || !fp_unmapped(p,l) || !fp_retire(p,l) || !fp_scrub_lease(p,l))
        eidolon_park();
    --space->leaf_tables;
}
/* Leaf tables a launch may need: those its image spans, and one per
   2 MiB of anonymous memory it may map, up to the whole range. */
static unsigned leaf_allowance(unsigned image_leaves,unsigned pages) {
    const unsigned anon=pages<ANON_LEAVES?pages:ANON_LEAVES;
    return image_leaves+anon<LEAVES?image_leaves+anon:LEAVES;
}
static int backing_begin(gu_address_space *space,fp_pool *p,unsigned fixed,unsigned leaves,
                         uint64_t parent,unsigned pages,unsigned total_budget,int stored,unsigned eager_leaves) {
    if(!p || space->active_owner || space->live_pages || space->reserved_pages ||
       space->image_pages || space->stack_pages || space->stack_pt || space->control_frames ||
       space->root_pt || space->window_pd || space->leaf_tables) return 0;
    if(total_budget && (fixed>total_budget || pages>total_budget-fixed)) return 0;
    unsigned budget=(total_budget?total_budget:fixed+pages)+leaves;
    unsigned reservation=budget;
#ifdef EIDOLON_LAUNCH
    fp_usage available;
    if(!fp_usage_read(p,parent,&available)) return 0;
    if(budget>available.limit) budget=available.limit;
    reservation=0;
#endif
    if(!fp_open_incarnation(p,parent,budget,reservation,fixed+eager_leaves,
                            &space->active_owner,space->image_leases))
        return 0;
    space->demand=(unsigned)stored;
    space->peak_pages=0;
    space->spans_touched=0;
    return 1;
}
unsigned gu_rt_stack_frames(gu_address_space *space) { return space->stack_pages; }
unsigned gu_rt_control_frames(gu_address_space *space) { return space->control_frames; }
uint64_t gu_rt_cr3(gu_address_space *space) { return (uintptr_t)space->root_pt; }
/* The worker is stopped. Copy the ABI union to or from a resident snapshot;
   adjacent guest PTEs need not select adjacent physical pages. */
static unsigned stack_slot(uint64_t v) { return (unsigned)((v>>12)&511); }
static uint64_t thread_base(unsigned slot) { return GU_THREAD_BASE+slot*GU_THREAD_STRIDE; }
_Static_assert(GU_THREAD_MAIL_PAGES==FP_NATIVE_MAIL_FRAMES &&
               GU_THREAD_BASE>=USTACK_TOP+PAGE &&
               (GU_THREAD_BASE>>21)==(GU_STACK>>21) &&
               ((GU_THREAD_BASE+GU_EXTRA_THREADS*GU_THREAD_STRIDE-1)>>21)==(GU_STACK>>21) &&
               (GU_THREAD_STACK_FIRST+GU_THREAD_STACK_PAGES)*PAGE<=GU_THREAD_STRIDE,
               "secondary stacks and mailboxes fit the high leaf");
static unsigned thread_page(unsigned slot,unsigned i) {
    return stack_slot(thread_base(slot))+i+(i>=GU_THREAD_MAIL_PAGES?1:0);
}
uint64_t gu_rt_thread_create(gu_address_space *space,unsigned slot) {
    if(slot>=GU_EXTRA_THREADS || !space->active_owner || !space->stack_pt ||
       space->thread_leases[slot][0].serial) return 0;
    for(unsigned i=0;i<THREAD_FRAMES;i++)
        if(space->stack_pt[thread_page(slot,i)]) eidolon_park();
    fp_pool *p=frame_seed_pool();
    fp_lease *leases=space->thread_leases[slot];
    if(!fp_take_many(p,space->active_owner,THREAD_FRAMES,leases)) return 0;
    for(unsigned i=0;i<THREAD_FRAMES;i++) {
        uint8_t *page=fp_map(p,leases[i]);
        if(!page) eidolon_park();
        space->stack_pt[thread_page(slot,i)]=(uintptr_t)page|P|US|RW|NX;
    }
    return thread_base(slot)+(GU_THREAD_STACK_FIRST+GU_THREAD_STACK_PAGES)*PAGE;
}
void gu_rt_thread_release(gu_address_space *space,unsigned slot) {
    if(slot>=GU_EXTRA_THREADS || !space->thread_leases[slot][0].serial) return;
    uint64_t running_cr3;
    __asm__ volatile("mov %%cr3,%0":"=r"(running_cr3));
    if(!space->stack_pt || !space->active_owner || (running_cr3&PAGE_ADDR)==gu_rt_cr3(space))
        eidolon_park();
    fp_pool *p=frame_seed_pool();
    fp_lease *leases=space->thread_leases[slot];
    for(unsigned i=0;i<THREAD_FRAMES;i++) {
        uint64_t *pte=&space->stack_pt[thread_page(slot,i)];
        if(!(*pte&P) || leases[i].owner!=space->active_owner ||
           (*pte&PAGE_ADDR)!=(uintptr_t)fp_physical(p,leases[i].index)) eidolon_park();
        *pte=0;
        __asm__ volatile("" ::: "memory");
        if(!fp_unmapped(p,leases[i]) || !fp_retire(p,leases[i])) eidolon_park();
    }
    if(!fp_scrub_many(p,space->active_owner,leases,THREAD_FRAMES)) eidolon_park();
    for(unsigned i=0;i<THREAD_FRAMES;i++) leases[i].serial=0;
}
unsigned gu_rt_thread_frames(const gu_address_space *space) {
    unsigned used=0;
    for(unsigned i=0;i<GU_EXTRA_THREADS;i++)
        if(space->thread_leases[i][0].serial) used+=THREAD_FRAMES;
    return used;
}
void gu_rt_mail_copy(gu_address_space *space,unsigned thread_index,void *snapshot,unsigned write) {
    uint8_t *p=snapshot;
    size_t left=sizeof(gu_mail);
    if(space->control_frames!=CTRL_FRAMES || !space->active_owner) eidolon_park();
    if(thread_index>GU_EXTRA_THREADS ||
       (thread_index && !space->thread_leases[thread_index-1][0].serial)) eidolon_park();
    for(unsigned i=0;left;i++) {
        const size_t n=left>PAGE?PAGE:left;
        uint8_t *frame=thread_index?
            (uint8_t *)(uintptr_t)(space->stack_pt[thread_page(thread_index-1,i)]&PAGE_ADDR):
            space->mail_frames[i];
        if(!frame) eidolon_park();
        if(write) gu_copy_bytes(frame,p,n);
        else gu_copy_bytes(p,frame,n);
        p+=n; left-=n;
    }
}
unsigned gu_rt_image_frames(gu_address_space *space) { return space->image_pages; }
uint64_t gu_rt_backing_owner(gu_address_space *space) { return space->active_owner; }
void gu_rt_backing_stats(gu_address_space *space, unsigned *live,unsigned *peak,uint32_t *touched) {
    *live=space->live_pages; *peak=space->peak_pages; *touched=space->spans_touched;
}
#endif
/* The entry for v, or null where no leaf table maps it yet. */
static uint64_t *slot(GU_RT_PARAMS uint64_t v) {
#ifdef EIDOLON_RT_DEMAND
    uint64_t *t=leaf(space,v);
    return t?&t[(v>>12)&511]:0;
#else
    return &pt[(v-ELF_BASE)>>21][(v>>12)&511];
#endif
}
static unsigned char *user(GU_RT_PARAMS uint64_t v,unsigned w,unsigned x) {
    uint64_t e;
    if(v>=GU_STACK && v<USTACK_TOP) {
#ifdef EIDOLON_RT_DEMAND
        if(!space->stack_pt) return 0;
        e=space->stack_pt[stack_slot(v)];
#else
        return x?0:stack_base+(v-GU_STACK);
#endif
#ifdef EIDOLON_RT_DEMAND
    } else if(v>=GU_THREAD_BASE && v<GU_THREAD_BASE+GU_EXTRA_THREADS*GU_THREAD_STRIDE) {
        const uint64_t within=(v-GU_THREAD_BASE)%GU_THREAD_STRIDE;
        if(!space->stack_pt || within<GU_THREAD_STACK_FIRST*PAGE ||
           within>=(GU_THREAD_STACK_FIRST+GU_THREAD_STACK_PAGES)*PAGE) return 0;
        e=space->stack_pt[stack_slot(v)];
#endif
    } else {
        if(v<ELF_BASE || v>=ANON_END) return 0;
        const uint64_t *entry=slot(RT_SPACE v);
        if(!entry) return 0;
        e=*entry;
    }
    if(!(e&P) || (w && !(e&RW)) || (x && (e&NX))) return 0;
    return (uint8_t *)(uintptr_t)((e&PAGE_ADDR)|(v&(PAGE-1)));
}
#ifdef EIDOLON_RT_DEMAND
/* The leaf table must already be in place. */
static void map(GU_RT_PARAMS uint64_t v,uint8_t *p,uint64_t flags) {
    uint64_t *entry=slot(RT_SPACE v);
    if(!entry) eidolon_park();
    *entry=(uintptr_t)p|P|US|flags;
}
#else
static void map(GU_RT_PARAMS uint64_t v,uint8_t *p,uint64_t flags) { *slot(RT_SPACE v)=(uintptr_t)p|P|US|flags; }
#endif
enum { ELF_HEADER=64, ELF_PHENT=56, ELF_SEGMENTS=32, ELF_LOAD=1,
       ELF_DYNAMIC=2, ELF_INTERP=3, ELF_TLS=7, ELF_GNU_STACK=0x6474e551 };
typedef struct { uint64_t offset, address, file, memory; unsigned flags; } gu_load;
typedef struct { gu_image_start start; gu_load loads[ELF_SEGMENTS]; unsigned nload; } gu_elf;

/* Input is a fixed byte span or one immutable reader. The planner needs
   only the ELF header and bounded program-header table, not segment bytes. */
static int span_read(void *ctx,uint64_t offset,void *out,size_t n) {
    gu_copy_bytes(out,(const uint8_t *)ctx+offset,n);
    return 1;
}
/* Pages of a segment that hold file bytes start at its first page; the
   rest, zero-filled statics and .bss, start here. */
static uint64_t statics_start(const gu_load *l) {
    return l->file?align(l->address+l->file):l->address&~(uint64_t)(PAGE-1);
}
/* Statics end at statics_end: the program range for stored programs,
   where pages without file bytes are anonymous memory; zero where every
   page is an image page in the 4 MiB window. File bytes always lie in
   the window. */
static gu_elf_check plan_image(gu_elf_read reader,void *ctx,size_t size,gu_elf *plan,int stored,
                               uint64_t statics_end) {
    uint8_t elf[ELF_HEADER], table[ELF_SEGMENTS*ELF_PHENT];
    if(!reader || size<ELF_HEADER) return GU_ELF_INVALID;
    if(!reader(ctx,0,elf,sizeof(elf))) return GU_ELF_IO;
    if(le(elf,8)!=UINT64_C(0x00010102464c457f) ||
       le(elf+16,2)!=2 || le(elf+18,2)!=62 || le(elf+20,4)!=1 || le(elf+52,2)!=ELF_HEADER ||
       le(elf+54,2)!=ELF_PHENT) return GU_ELF_INVALID;
    /* The disk profile has no extra ABI version, flags or loader services.
       Embedded images keep their existing native/compatibility contracts. */
    if(stored && (elf[8] || le(elf+48,4))) return GU_ELF_INVALID;
    uint64_t entry=le(elf+24,8), off=le(elf+32,8), n=le(elf+56,2), phdr=0;
    if(!n || n>ELF_SEGMENTS || off<ELF_HEADER || off%8 || off>size || n*ELF_PHENT>size-off)
        return GU_ELF_INVALID;
    if(!reader(ctx,off,table,(size_t)n*ELF_PHENT)) return GU_ELF_IO;
    int executable=0;
    unsigned stack_headers=0;
    plan->nload=0;
    for(unsigned i=0;i<n;i++) {
        const uint8_t *p=table+i*ELF_PHENT;
        unsigned type=(unsigned)le(p,4),flags=(unsigned)le(p+4,4);
        if(type==ELF_DYNAMIC || type==ELF_INTERP) return GU_ELF_INVALID;
        if(type==ELF_GNU_STACK) {
            if(flags!=6 || stack_headers++) return GU_ELF_INVALID;
            if(stored && (le(p+32,8) || le(p+40,8))) return GU_ELF_INVALID;
            continue;
        }
#ifdef EIDOLON_GUEST_NATIVE
        if(type==ELF_TLS) return GU_ELF_INVALID;
#endif
        if(type!=ELF_LOAD) {
            if(stored) return GU_ELF_INVALID;
            continue;
        }
        uint64_t a=le(p+8,8),v=le(p+16,8),file=le(p+32,8),mem=le(p+40,8);
        const uint64_t end=statics_end?statics_end:ELF_BASE+ELF_MAX;
        if(!(flags&4) || flags>7 || (flags&3)==3 || !mem || file>mem || a>size || file>size-a ||
           v<ELF_BASE || v>=ELF_BASE+ELF_MAX || mem>end-v || file>ELF_BASE+ELF_MAX-v ||
           ((a^v)&(PAGE-1)) || le(p+48,8)!=PAGE) return GU_ELF_INVALID;
        for(unsigned j=0;j<plan->nload;j++) {
            const gu_load *other=&plan->loads[j];
            if((v&~(uint64_t)(PAGE-1))<align(other->address+other->memory) &&
               (other->address&~(uint64_t)(PAGE-1))<align(v+mem)) return GU_ELF_INVALID;
        }
        plan->loads[plan->nload++]=(gu_load){a,v,file,mem,flags};
        if((flags&1) && entry>=v && entry-v<file) executable=1;
        if(a<=off && off-a<=file && n*ELF_PHENT<=file-(off-a)) {
            if(phdr || (flags&2)) return GU_ELF_INVALID;
            phdr=v+off-a;
        }
    }
#ifdef EIDOLON_GUEST_NATIVE
    if(stack_headers!=1) return GU_ELF_INVALID;
#else
    if(stored && stack_headers!=1) return GU_ELF_INVALID;
#endif
    if(!phdr || !executable) return GU_ELF_INVALID;
    plan->start=(gu_image_start){entry,phdr,ELF_PHENT,n,USTACK_TOP};
    return GU_ELF_OK;
}

gu_elf_check gu_rt_inspect_static_read(gu_elf_read reader,void *ctx,size_t size,gu_static_elf_info *info) {
    gu_elf plan;
    if(!info || size>GU_RT_STATIC_ELF_FILE_MAX) return GU_ELF_INVALID;
    gu_elf_check rc=plan_image(reader,ctx,size,&plan,1,GU_RT_WINDOW_END);
    if(rc!=GU_ELF_OK) return rc;
    unsigned pages=0, statics=0;
    for(unsigned i=0;i<plan.nload;i++) {
        const gu_load *l=&plan.loads[i];
        const uint64_t first=l->address&~(uint64_t)(PAGE-1), zero=statics_start(l);
        pages+=(unsigned)((zero-first)/PAGE);
        statics+=(unsigned)((align(l->address+l->memory)-zero)/PAGE);
    }
    *info=(gu_static_elf_info){plan.start.entry,plan.start.phdr,plan.nload,pages,statics};
    return GU_ELF_OK;
}

int gu_rt_inspect_static(const uint8_t *elf,size_t size,gu_static_elf_info *info) {
    return elf && gu_rt_inspect_static_read(span_read,(void *)elf,size,info)==GU_ELF_OK;
}

#ifdef EIDOLON_RT_DEMAND
static void control_map(gu_address_space *space, fp_pool *p,fp_lease *fixed) {
    uint64_t *frames[FP_NATIVE_TABLE_FRAMES];
    for(unsigned i=0;i<FP_NATIVE_TABLE_FRAMES;i++) {
        /* Deliberately separate the two mailbox pages in the allocation
           batch so no resident access can assume adjacency. */
        frames[i]=(uint64_t *)(void *)fp_map(p,fixed[1+i]);
        if(!frames[i]) eidolon_park();
    }
    space->root_pt=frames[ROOT]; space->stack_pt=frames[HIGH];
    uint64_t *pdpt=frames[PDPT], *up=frames[UP], *worker_pd=frames[LOW+1];
    space->root_pt[0]=(uintptr_t)pdpt|P|RW|US;
    for(unsigned g=0;g<4;g++) {
        uint64_t *pd=frames[LOW+g];
        pdpt[g]=(uintptr_t)pd|P|RW|(g==1?US:0);
        for(unsigned i=0;i<512;i++) pd[i]=((uint64_t)g<<30)|((uint64_t)i<<21)|P|RW|LARGE;
    }
    pdpt[4]=(uintptr_t)up|P|RW|US;
    up[1]=(uintptr_t)space->stack_pt|P|RW|US;
    /* The program range starts empty; leaf tables come when first needed. */
    for(unsigned i=FIRST_PDE;i<512;i++) worker_pd[i]=0;
    space->window_pd=worker_pd;
    space->leaf_tables=0;
    const unsigned at=(GU_MAIL>>12)&511;
    for(unsigned i=0;i<FP_NATIVE_MAIL_FRAMES;i++) {
        space->mail_frames[i]=fp_map(p,fixed[i?CTRL_FRAMES-1:0]);
        if(!space->mail_frames[i]) eidolon_park();
        space->stack_pt[at+i]=(uintptr_t)space->mail_frames[i]|P|US|RW|NX;
    }
    space->control_frames=CTRL_FRAMES;
}
static void backing_unmap(gu_address_space *space, uint64_t addr,uint64_t end) {
    fp_pool *p=frame_seed_pool();
    for(uint64_t q=addr;q<end;) {
        const uint64_t next=(q|(UINT64_C(2097152)-1))+1, stop=next<end?next:end;
        uint64_t *t=leaf(space,q);
        if(!t) { q=stop; continue; }
        for(;q<stop;q+=PAGE) {
            uint64_t *pte=&t[(q>>12)&511];
            if(!(*pte&P)) continue;
            /* gu_resume restored host CR3; global guest PTEs and PCID
               are disabled. The frame allocator scrubs after revocation. */
            const fp_lease l=entry_lease(space,p,*pte);
            if(!space->live_pages) eidolon_park();
            *pte=0;
            __asm__ volatile("" ::: "memory");
            if(!fp_unmapped(p,l) || !fp_retire(p,l) || !fp_scrub_lease(p,l)) eidolon_park();
            --space->live_pages;
        }
        leaf_drop_empty(space,stop-PAGE);
    }
}
void gu_rt_backing_reclaim(gu_address_space *space) {
    if(!space->active_owner) return;
    fp_pool *p=frame_seed_pool();
    if(space->control_frames) {
        uint64_t running_cr3;
        __asm__ volatile("mov %%cr3,%0":"=r"(running_cr3));
        if(space->control_frames!=CTRL_FRAMES || !space->root_pt || (running_cr3&PAGE_ADDR)==gu_rt_cr3(space))
            eidolon_park();
        for(unsigned i=0;i<GU_EXTRA_THREADS;i++) gu_rt_thread_release(space,i);
    }
    for(unsigned i=0;i<space->image_pages;i++) {
        fp_lease l=space->image_leases[i];
        uint64_t *pte=slot(RT_SPACE space->image_virtual[i]);
        if(!pte || !(*pte&P) || l.owner!=space->active_owner ||
           (uintptr_t)fp_physical(p,l.index)!=(*pte&PAGE_ADDR)) eidolon_park();
        *pte=0;
        __asm__ volatile("" ::: "memory");
        if(!fp_unmapped(p,l) || !fp_retire(p,l)) eidolon_park();
    }
    for(unsigned i=0;i<space->stack_pages;i++){
        fp_lease l=space->image_leases[space->image_pages+i];
        uint64_t *pte=&space->stack_pt[stack_slot(GU_STACK)+i];
        if(!(*pte&P) || l.owner!=space->active_owner ||
           (uintptr_t)fp_physical(p,l.index)!=(*pte&PAGE_ADDR)) eidolon_park();
        *pte=0;
        __asm__ volatile("" ::: "memory");
        if(!fp_unmapped(p,l) || !fp_retire(p,l)) eidolon_park();
    }
    /* With the image entries cleared, every page left in the range is
       anonymous memory the program mapped. */
    if(space->window_pd) backing_unmap(space,ELF_BASE,GU_RT_WINDOW_END);
    gu_zero_bytes(space->virtual_pages,sizeof(space->virtual_pages));
    space->reserved_pages=space->demand=0;
    unsigned fixed=space->image_pages+space->stack_pages;
    if(space->control_frames) {
        /* No entry path still names this CR3. Invalidate the root and drop
           all resident aliases before retiring the mailbox and hierarchy. */
        space->root_pt[0]=0;
        space->root_pt=0;
        __asm__ volatile("" ::: "memory");
        for(unsigned i=FIRST_PDE;i<512;i++) {
            const uint64_t e=space->window_pd[i];
            if(!(e&P)) continue;
            const fp_lease l=entry_lease(space,p,e);
            space->window_pd[i]=0;
            if(!space->leaf_tables || !fp_unmapped(p,l) || !fp_retire(p,l) || !fp_scrub_lease(p,l))
                eidolon_park();
            --space->leaf_tables;
        }
        if(space->leaf_tables) eidolon_park();
        space->window_pd=0;
        for(unsigned i=0;i<FP_NATIVE_MAIL_FRAMES;i++) space->mail_frames[i]=0;
        space->stack_pt=0;
        __asm__ volatile("" ::: "memory");
        for(unsigned i=0;i<space->control_frames;i++) {
            fp_lease l=space->image_leases[fixed+i];
            if(l.owner!=space->active_owner || !fp_unmapped(p,l) || !fp_retire(p,l)) eidolon_park();
        }
        fixed+=space->control_frames;
    }
    if(fixed && !fp_scrub_many(p,space->active_owner,space->image_leases,fixed)) eidolon_park();
    space->image_pages=space->stack_pages=space->control_frames=0;
    space->stack_pt=0;
    fp_usage u;
    if(space->live_pages || !fp_usage_read(p,space->active_owner,&u) || u.subtree_used ||
       !fp_close_budget(p,space->active_owner) || !fp_drop_incarnation(p,space->active_owner)) eidolon_park();
    space->active_owner=0;
}
#endif
#ifdef EIDOLON_RT_DEMAND
/* Replay R4's scan. Every byte of every executable page is examined in
   load order, carrying the last bytes across pages that follow each other
   in memory. A candidate is cpuid (0F A2), xgetbv (0F 01 D0), rdrand, rdseed
   or rdpid (0F C7 with a register operand and reg 6 or 7) or xbegin (C7 F8); its
   starts are its first byte and every earlier prefix byte, up to an
   instruction's 15 bytes. Where ring-3 cpuid faults (R4.3) cpuid is not a
   candidate: the fault catches it wherever it is. tools/guard_scan.py is
   the same rule in Python (--cpuid-faults). */
enum { GUARD_HISTORY=32, GUARD_LONGEST=15 };
unsigned gu_rt_cpuid_faults;
unsigned gu_rt_scan_classes=GU_SCAN_ALL;
typedef struct { uint64_t last; unsigned n, at; uint8_t hist[GUARD_HISTORY]; } guard_scan;
static int guard_prefix(uint8_t b) {
    return b==0x26 || b==0x2e || b==0x36 || b==0x3e || b==0x64 || b==0x65 || b==0x66 ||
           b==0x67 || b==0xf0 || b==0xf2 || b==0xf3 || (b>=0x40 && b<=0x4f);
}
static void guard_add(gu_guard *guard,uint64_t at) {
    /* R4.4: the page holding the start, for stepping. */
    if(at>=ELF_BASE && at-ELF_BASE<ELF_MAX) {
        const uint64_t k=(at-ELF_BASE)/PAGE;
        guard->pages[k/64]|=UINT64_C(1)<<(k%64);
    }
    for(unsigned i=0;i<guard->nall && i<GU_GUARD_MAX;i++)
        if(guard->all[i]==at) goto listed;
    if(guard->nall<GU_GUARD_MAX) guard->all[guard->nall++]=at;
    else guard->nall=GU_GUARD_MAX+1;
listed:
    for(unsigned i=0;i<guard->count && i<GU_GUARD_SLOTS;i++)
        if(guard->start[i]==at) return;
    if(guard->count<GU_GUARD_SLOTS) guard->start[guard->count]=at;
    if(guard->count<=GU_GUARD_SLOTS) ++guard->count;
}
/* back bytes before the current one, within this run of pages. */
static uint8_t guard_back(const guard_scan *g,unsigned back) {
    return g->hist[(g->at+GUARD_HISTORY-back)%GUARD_HISTORY];
}
static void guard_candidate(gu_guard *space,const guard_scan *g,uint64_t here,unsigned first) {
    /* The opcode's own page too: an instruction can start on one page and
       end on the next. */
    if(here>=ELF_BASE && here-ELF_BASE<ELF_MAX) {
        const uint64_t k=(here-ELF_BASE)/PAGE;
        space->pages[k/64]|=UINT64_C(1)<<(k%64);
    }
    guard_add(space,here-first);
    for(unsigned k=first+1;k<g->n && k-first<GUARD_LONGEST && guard_prefix(guard_back(g,k));k++)
        guard_add(space,here-k);
}
static void guard_page(gu_guard *space,guard_scan *g,uint64_t q,const uint8_t *p) {
    if(g->n && g->last+PAGE!=q) g->n=0;
    g->last=q;
    for(unsigned i=0;i<PAGE;i++) {
        g->at=(g->at+1)%GUARD_HISTORY;
        g->hist[g->at]=p[i];
        if(g->n<GUARD_HISTORY) ++g->n;
        const uint8_t b=p[i];
        if(g->n>=2) {
            const uint8_t a=guard_back(g,1);
            if((a==0x0f && b==0xa2 && (gu_rt_scan_classes&GU_SCAN_CPUID) && !gu_rt_cpuid_faults) ||
               (a==0xc7 && b==0xf8 && (gu_rt_scan_classes&GU_SCAN_XBEGIN)))
                guard_candidate(space,g,q+i,1);
        }
        if(g->n>=3 && guard_back(g,2)==0x0f && guard_back(g,1)==0xc7 && b>>6==3 &&
           (((b>>3)&7)==6?gu_rt_scan_classes&GU_SCAN_RDRAND:((b>>3)&7)==7?gu_rt_scan_classes&GU_SCAN_RDSEED:0))
            guard_candidate(space,g,q+i,2);
        if(g->n>=3 && guard_back(g,2)==0x0f && guard_back(g,1)==0x01 && b==0xd0 &&
           (gu_rt_scan_classes&GU_SCAN_XGETBV))
            guard_candidate(space,g,q+i,2);
    }
}
/* Without memset: this file links into images that do not provide it. */
static void guard_reset(gu_guard *g) {
    volatile uint8_t *p=(volatile uint8_t *)g;
    for(size_t i=0;i<sizeof(*g);i++) p[i]=0;
    g->klass=GU_GUARD_CLEAN;
}
static void guard_finish(gu_guard *guard) {
    guard->klass=!guard->count?GU_GUARD_CLEAN:
        guard->count<=GU_GUARD_SLOTS?GU_GUARD_GUARDED:GU_GUARD_OVERFLOW;
}
static void guard_mark(gu_guard *guard,uint64_t at) {
    if(at<ELF_BASE || at-ELF_BASE>=ELF_MAX) return;
    const uint64_t k=(at-ELF_BASE)/PAGE;
    guard->pages[k/64]|=UINT64_C(1)<<(k%64);
}
/* R4.4: the mechanism for each start, by the launch's mode (runtime.h).
   NATIVE uses none. EXACT steps every marked page. VIRTUAL gives the
   debug registers whole pages, fewest starts first, while four slots
   last, and steps the rest; with at most four starts that is the guard. */
static void guard_mechanism(gu_address_space *space) {
    gu_guard *g=&space->guard;
    g->dr_count=0;
    if(g->klass==GU_GUARD_CLEAN || space->mediation==GU_MEDIATE_NATIVE) {
        for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++) g->pages[w]=0;
        return;
    }
    if(space->mediation==GU_MEDIATE_VIRTUAL && g->nall<=GU_GUARD_MAX) {
        uint64_t covered=0; /* bit i: all[i] has a debug register */
        for(;;) {
            /* The uncovered page with fewest starts. */
            uint64_t best=0; unsigned best_n=0;
            for(unsigned i=0;i<g->nall;i++) {
                if((covered>>i)&1) continue;
                const uint64_t page=g->all[i]&~(uint64_t)(PAGE-1);
                unsigned n=0;
                for(unsigned j=0;j<g->nall;j++) n+=!((covered>>j)&1) && (g->all[j]&~(uint64_t)(PAGE-1))==page;
                if(!best_n || n<best_n) { best=page; best_n=n; }
            }
            if(!best_n || g->dr_count+best_n>GU_GUARD_SLOTS) break;
            for(unsigned i=0;i<g->nall;i++)
                if(!((covered>>i)&1) && (g->all[i]&~(uint64_t)(PAGE-1))==best) {
                    covered|=UINT64_C(1)<<i;
                    g->start[g->dr_count++]=g->all[i];
                }
        }
        /* Step what the debug registers do not cover: the page of each
           start left, and the page its last byte could reach. */
        for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++) g->pages[w]=0;
        for(unsigned i=0;i<g->nall;i++)
            if(!((covered>>i)&1)) { guard_mark(g,g->all[i]); guard_mark(g,g->all[i]+GUARD_LONGEST-1); }
    }
    int any=0;
    for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++) any|=g->pages[w]!=0;
    if(!any) return;
    g->stepped=1;
    for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++)
        for(uint64_t bits=g->pages[w];bits;bits&=bits-1) {
            const uint64_t q=ELF_BASE+((uint64_t)w*64+(unsigned)__builtin_ctzll(bits))*PAGE;
            uint64_t *e=slot(space,q);
            if(!e || !(*e&P)) { g->pages[w]&=~(UINT64_C(1)<<((q-ELF_BASE)/PAGE%64)); continue; }
            *e|=NX;
        }
}
#endif
static int segment_read(gu_elf_read reader,void *ctx,const gu_load *l,uint64_t at,void *out,size_t n) {
    return reader(ctx,l->offset+(at-l->address),out,n);
}
#ifdef EIDOLON_RT_DEMAND
/* The same scan over a stored image's file, before anything is mapped:
   what a launch reports and records. The scan of the mapped pages in
   prepare_image is the one the guard uses; both read the same pinned
   bytes in the same order. */
gu_elf_check gu_rt_guard_read(gu_elf_read reader,void *ctx,size_t size,gu_guard *out) {
    static _Alignas(PAGE) uint8_t page[PAGE]; /* one launch at a time, on the boot processor */
    gu_elf plan;
    guard_reset(out);
    if(size>GU_RT_STATIC_ELF_FILE_MAX) return GU_ELF_INVALID;
    const gu_elf_check rc=plan_image(reader,ctx,size,&plan,1,GU_RT_WINDOW_END);
    if(rc!=GU_ELF_OK) return rc;
    guard_scan scan={0,0,0,{0}};
    for(unsigned i=0;i<plan.nload;i++) {
        const gu_load *l=&plan.loads[i];
        if(!(l->flags&1)) continue;
        const uint64_t v=l->address, end=statics_start(l), file_end=v+l->file;
        for(uint64_t q=v&~(uint64_t)(PAGE-1);q<end;q+=PAGE) {
            gu_zero_bytes(page,PAGE);
            const uint64_t from=q>v?q:v, to=q+PAGE<file_end?q+PAGE:file_end;
            if(from<to && !segment_read(reader,ctx,l,from,page+(from-q),(size_t)(to-from))) return GU_ELF_IO;
            guard_page(out,&scan,q,page);
        }
    }
    guard_finish(out);
    return GU_ELF_OK;
}
#endif
#ifndef EIDOLON_RT_DEMAND
static uint64_t *host_pd;
#endif
static int prepare_image(GU_RT_PARAMS gu_elf_read reader,void *ctx,size_t size,gu_image_start *start,int stored RT_BUDGET_PARAMS) {
#ifndef EIDOLON_RT_DEMAND
    if(!host_pd || !stack_base) return GU_PREPARE_PLAN;
#endif
    gu_elf plan;
    if(!start) return GU_PREPARE_PLAN;
#ifdef EIDOLON_RT_DEMAND
    /* A stored program's zero-filled statics are anonymous memory under
       its budget; an embedded image keeps them as image pages. */
    const uint64_t statics_end=stored?GU_RT_WINDOW_END:0;
#else
    const uint64_t statics_end=0;
#endif
    const gu_elf_check checked=plan_image(reader,ctx,size,&plan,stored,statics_end);
    if(checked!=GU_ELF_OK) return checked==GU_ELF_IO?GU_PREPARE_IO:GU_PREPARE_PLAN;
#ifdef EIDOLON_RT_DEMAND
    unsigned required=0, statics=0, image_leaves=0, eager=0;
    uint64_t spanned[LEAVES/64]={0};
    for(unsigned i=0;i<plan.nload;i++){
        const gu_load *l=&plan.loads[i];
        const uint64_t first=l->address&~(uint64_t)(PAGE-1), end=align(l->address+l->memory);
        const uint64_t zero=statics_end?statics_start(l):end;
        required+=(unsigned)((zero-first)/PAGE);
        statics+=(unsigned)((end-zero)/PAGE);
        for(uint64_t q=first;q<zero;q=(q|(UINT64_C(2097152)-1))+1)
            eager|=1u<<(unsigned)((q-ELF_BASE)>>21);
        for(uint64_t q=first;q<end;q=(q|(UINT64_C(2097152)-1))+1) {
            const unsigned k=(unsigned)((q-ELF_BASE)>>21);
            if(!(spanned[k/64]>>(k%64)&1)) ++image_leaves;
            spanned[k/64]|=UINT64_C(1)<<(k%64);
        }
    }
    if(!required || required>FP_NATIVE_IMAGE_FRAMES) return GU_PREPARE_PLAN;
    const unsigned most=stored?ANON_PAGES:BACKING_PAGES;
    if(pages>most) pages=most;
    if(statics>pages) return GU_PREPARE_MEMORY;
    fp_pool *pool=frame_seed_pool();
    _Static_assert(GU_RT_EAGER_LEAVES==2,"eager image leaf bitmap");
    const unsigned eager_count=(eager&1)+((eager>>1)&1);
    const unsigned controls_at=required+FP_NATIVE_STACK_FRAMES, eager_at=controls_at+CTRL_FRAMES;
    if(!backing_begin(space,pool,eager_at,leaf_allowance(image_leaves,pages),
                      parent,pages,total_budget,stored,eager_count))
        return GU_PREPARE_MEMORY;
    control_map(space,pool,space->image_leases+controls_at);
    for(unsigned i=0,n=0;i<GU_RT_EAGER_LEAVES;i++)
        if(eager&(1u<<i))
            leaf_install(space,ELF_BASE+((uint64_t)i<<21),pool,space->image_leases[eager_at+n++]);
    int read_failed=0;
    guard_scan guard={0,0,0,{0}};
    guard_reset(&space->guard);
#else
#ifdef EIDOLON_RT_REF
    gu_zero_bytes(image,sizeof(image));
#endif
#endif
    for(unsigned i=0;i<plan.nload;i++) {
        const gu_load *l=&plan.loads[i];
        uint64_t v=l->address, first=v&~(uint64_t)(PAGE-1), end=align(v+l->memory);
#ifdef EIDOLON_RT_DEMAND
        if(statics_end) end=statics_start(l);
        for(uint64_t q=first;q<end;q+=PAGE) {
            if(!leaf(space,q)) eidolon_park();
            uint8_t *phys=fp_map(pool,space->image_leases[space->image_pages]);
            if(!phys) eidolon_park();
            gu_zero_bytes(phys,PAGE);
            const uint64_t copy_start=q>v?q:v, file_end=v+l->file;
            const uint64_t copy_end=q+PAGE<file_end?q+PAGE:file_end;
            if(!read_failed && copy_start<copy_end &&
               !segment_read(reader,ctx,l,copy_start,phys+(copy_start-q),
                             (size_t)(copy_end-copy_start)))
                read_failed=1;
            space->image_virtual[space->image_pages++]=q;
            if(stored && (l->flags&1)) guard_page(&space->guard,&guard,q,phys);
            map(RT_SPACE q,phys,(l->flags&2?RW:0)|(l->flags&1?0:NX));
        }
#else
#ifndef EIDOLON_RT_REF
        /* Initialize every byte that becomes resident; ranges outside
           the file (leading slack, BSS and trailing slack) are zero. */
        gu_zero_bytes(image+(first-ELF_BASE),(size_t)(v-first));
        gu_zero_bytes(image+(v+l->file-ELF_BASE),(size_t)(end-v-l->file));
#endif
        if(l->file && !segment_read(reader,ctx,l,v,image+(v-ELF_BASE),(size_t)l->file))
            return GU_PREPARE_IO;
#endif
    }
#ifndef EIDOLON_RT_DEMAND
    gu_zero_bytes(pt,sizeof(pt));
    for(unsigned i=0;i<plan.nload;i++) {
        const gu_load *l=&plan.loads[i];
        const uint64_t first=l->address&~(uint64_t)(PAGE-1), end=align(l->address+l->memory);
        for(uint64_t q=first;q<end;q+=PAGE)
            map(RT_SPACE q,image+(q-ELF_BASE),(l->flags&2?RW:0)|(l->flags&1?0:NX));
    }
    for(unsigned i=0;i<PDIRS;i++) host_pd[((ELF_BASE>>21)&511)+i]=(uintptr_t)pt[i]|P|RW|US;
#endif
#ifdef EIDOLON_RT_DEMAND
    for(unsigned i=0;i<FP_NATIVE_STACK_FRAMES;i++) {
        uint8_t *phys=fp_map(pool,space->image_leases[space->image_pages+i]);
        if(!phys) eidolon_park();
        space->stack_pt[stack_slot(GU_STACK)+i]=(uintptr_t)phys|P|US|RW|NX;
        ++space->stack_pages;
    }
    if(read_failed) {
        gu_rt_backing_reclaim(space);
        return GU_PREPARE_IO;
    }
    for(unsigned i=0;statics && i<plan.nload;i++) {
        const gu_load *l=&plan.loads[i];
        const unsigned kind=l->flags&2?VIRTUAL_RW:l->flags&1?VIRTUAL_RX:VIRTUAL_RO;
        const uint64_t end=align(l->address+l->memory);
        for(uint64_t q=statics_start(l);q<end;q+=PAGE) virtual_set(space,q,kind);
    }
    space->reserved_pages=statics;
    guard_finish(&space->guard);
    guard_mechanism(space);
#endif
    *start=plan.start;
    return GU_PREPARE_OK;
}
#ifdef EIDOLON_RT_DEMAND
int gu_rt_prepare(gu_address_space *space, const uint8_t *elf,size_t size,gu_image_start *start) {
    return elf?prepare_image(RT_SPACE span_read,(void *)elf,size,start,0,FRAME_SEED_NATIVE_PARENT,
                             BACKING_PAGES,BACKING_PAGES+FP_NATIVE_FIXED_FRAMES):GU_PREPARE_PLAN;
}
int gu_rt_prepare_read(gu_address_space *space,gu_elf_read reader,void *ctx,size_t size,gu_image_start *start,
                       uint64_t parent,unsigned pages,unsigned total_budget) {
    return reader && size<=GU_RT_STATIC_ELF_FILE_MAX?
           prepare_image(RT_SPACE reader,ctx,size,start,1,parent,pages,total_budget):
           GU_PREPARE_PLAN;
}
#else
static int prepare_arrays(gu_elf_read reader,void *ctx,size_t size,uint64_t pd[512],uint8_t *stack,
                                  gu_image_start *start,int stored) {
    if(!pd || !stack) return GU_PREPARE_PLAN;
    host_pd=pd; stack_base=stack;
    const int rc=prepare_image(RT_SPACE reader,ctx,size,start,stored);
    host_pd=0;
    return rc;
}
int gu_rt_prepare(const uint8_t *elf,size_t size,uint64_t pd[512],uint64_t high[512],uint8_t *stack,
                  gu_image_start *start) {
    (void)high;
    return elf && prepare_arrays(span_read,(void *)elf,size,pd,stack,start,0)==GU_PREPARE_OK;
}
int gu_rt_prepare_read(gu_elf_read reader,void *ctx,size_t size,uint64_t pd[512],
                       uint64_t high[512],uint8_t *stack,gu_image_start *start) {
    (void)high;
    return reader && size<=GU_RT_STATIC_ELF_FILE_MAX?prepare_arrays(reader,ctx,size,pd,stack,start,1):
           GU_PREPARE_PLAN;
}
#endif
static int stack_write(GU_RT_PARAMS uint64_t va,const uint8_t *src,size_t n) {
    while(n) {
        uint8_t *p=user(RT_SPACE va,1,0);
        if(!p) return 0;
        size_t take=PAGE-(unsigned)(va&(PAGE-1));
        if(take>n) take=n;
        gu_copy_bytes(p,src,take);
        va+=take; src+=take; n-=take;
    }
    return 1;
}
uint64_t gu_rt_startup(GU_RT_PARAMS const gu_startup_spec *spec,gu_image_start *start) {
    if(!spec || !start || spec->argc>GU_ARG_COUNT_MAX || spec->ncaps>GU_LAUNCH_CAPS_MAX ||
       (spec->argc && !spec->args) || (spec->ncaps && !spec->caps)) return 0;
    uint64_t text=0;
    for(unsigned i=0;i<spec->argc;i++) {
        uint64_t n=0;
        if(!spec->args[i]) return 0;
        while(spec->args[i][n]) if(++n>GU_ARG_BYTES_MAX) return 0;
        text+=n+1;
    }
    if(text>GU_ARG_TOTAL_MAX) return 0;
    enum { BLOCK_MAX=sizeof(gu_startup)+(GU_LAUNCH_CAPS_MAX*sizeof(gu_cap))+
                      ((GU_ARG_COUNT_MAX+1)*sizeof(uint64_t))+GU_ARG_TOTAL_MAX };
    _Alignas(8) uint8_t block[BLOCK_MAX];
    const uint64_t caps_at=sizeof(gu_startup);
    const uint64_t argv_at=caps_at+spec->ncaps*sizeof(gu_cap);
    const uint64_t text_at=argv_at+(spec->argc+1)*sizeof(uint64_t);
    const uint64_t total=text_at+text;
    uint64_t base=(start->stack_top-total)&~(uint64_t)15;
    if(base<GU_STACK+16) return 0;
    base-=8;
    if(base+total>start->stack_top) return 0;
    gu_startup record;
    record.version=GU_LAUNCH_VERSION;
    record.argc=spec->argc;
    record.argv=base+argv_at;
    record.time_ms=spec->time_ms;
    record.memory_bytes=spec->memory_bytes;
    record.caps=spec->ncaps?base+caps_at:0;
    record.ncaps=spec->ncaps;
    gu_copy_bytes(block,&record,sizeof(record));
    gu_copy_bytes(block+caps_at,spec->caps,spec->ncaps*sizeof(gu_cap));
    uint64_t *argv=(uint64_t *)(void *)(block+argv_at);
    uint64_t at=text_at;
    for(unsigned i=0;i<spec->argc;i++) {
        uint64_t n=0;
        while(spec->args[i][n]) n++;
        argv[i]=base+at;
        gu_copy_bytes(block+at,spec->args[i],(size_t)n);
        block[at+n]=0;
        at+=n+1;
    }
    argv[spec->argc]=0;
    return stack_write(RT_SPACE base,block,(size_t)total)?base:0;
}
/* This interface knows native permission bits and bounded arenas, not
   syscall numbers, Linux flags, file descriptors or process semantics. */
int gu_rt_span(GU_RT_PARAMS uint64_t addr,uint64_t len,unsigned perm) {
    if(perm&~(GU_PERM_WRITE|GU_PERM_EXEC) || !len || addr>UINT64_MAX-len) return 0;
    for(uint64_t at=addr,left=len;left;) {
        if(!user(RT_SPACE at,perm&GU_PERM_WRITE,perm&GU_PERM_EXEC)) {
#ifdef EIDOLON_RT_DEMAND
            if(!space->demand) return 0;
            const unsigned kind=virtual_page(space,at);
            if(!kind || ((perm&GU_PERM_WRITE) && kind!=VIRTUAL_RW) ||
               ((perm&GU_PERM_EXEC) && kind!=VIRTUAL_RX)) return 0;
#else
            return 0;
#endif
        }
        uint64_t take=PAGE-(at&(PAGE-1));
        if(take>=left) return 1;
        at+=take; left-=take;
    }
    return 0;
}
#ifdef EIDOLON_RT_DEMAND
unsigned gu_rt_fault(gu_address_space *space,uint64_t addr,uint64_t error) {
    enum { FAULT_WRITE=2, FAULT_USER=4, FAULT_EXEC=16 };
    if(!space->demand || !space->active_owner || !space->window_pd ||
       !(error&FAULT_USER) || (error&~(uint64_t)(FAULT_USER|FAULT_WRITE|FAULT_EXEC)))
        return GU_RT_FAULT_UNHANDLED;
    const unsigned kind=virtual_page(space,addr);
    if(!kind || ((error&FAULT_WRITE) && kind!=VIRTUAL_RW) ||
       ((error&FAULT_EXEC) && kind!=VIRTUAL_RX)) return GU_RT_FAULT_UNHANDLED;
    uint64_t *entry=slot(RT_SPACE addr);
    if(entry && (*entry&P))
        return user(RT_SPACE addr,error&FAULT_WRITE,error&FAULT_EXEC)?
            GU_RT_FAULT_RETRY:GU_RT_FAULT_UNHANDLED;
    if(entry && *entry) return GU_RT_FAULT_UNHANDLED;
    fp_pool *p=frame_seed_pool();
    fp_lease leases[2];
    const unsigned need=entry?1:2;
    if(!fp_take_many(p,space->active_owner,need,leases)) return GU_RT_FAULT_OOM;
    if(!entry) leaf_install(space,addr,p,leases[0]);
    const fp_lease page=leases[need-1];
    uint8_t *phys=fp_map(p,page);
    if(!phys) eidolon_park();
    space->spans_touched|=UINT32_C(1)<<frame_seed_span(page.index);
    map(RT_SPACE addr,phys,kind==VIRTUAL_RW?RW|NX:kind==VIRTUAL_RX?0:NX);
    ++space->live_pages;
    if(space->peak_pages<space->live_pages) space->peak_pages=space->live_pages;
    return GU_RT_FAULT_RETRY;
}
#endif
#ifdef EIDOLON_RT_DEMAND
/* Replay R4.4: stepping's view of the page tables. */
int gu_rt_step_page(const gu_address_space *space,uint64_t v) {
    if(!space->guard.stepped || v<ELF_BASE || v-ELF_BASE>=ELF_MAX) return 0;
    const uint64_t k=(v-ELF_BASE)/PAGE;
    return (int)((space->guard.pages[k/64]>>(k%64))&1);
}
int gu_rt_step_grant(gu_address_space *space,uint64_t v,int on) {
    if(!gu_rt_step_page(space,v)) return 0;
    uint64_t *e=slot(RT_SPACE v);
    if(!e || !(*e&P)) eidolon_park();
    /* No TLB flush is needed: every entry to ring 3 and every return
       from it writes CR3, and this kernel does not use PCID. */
    *e=on?*e&~NX:*e|NX;
    return 1;
}
int gu_rt_step_sealed(const gu_address_space *space) {
    if(!space->guard.stepped) return 1;
    for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++)
        for(uint64_t bits=space->guard.pages[w];bits;bits&=bits-1) {
            const uint64_t q=ELF_BASE+((uint64_t)w*64+(unsigned)__builtin_ctzll(bits))*PAGE;
            const uint64_t *e=slot((gu_address_space *)space,q);
            if(!e || !(*e&NX)) return 0;
        }
    return 1;
}
void gu_rt_step_reseal(gu_address_space *space) {
    for(unsigned w=0;w<GU_GUARD_PAGE_WORDS;w++)
        for(uint64_t bits=space->guard.pages[w];bits;bits&=bits-1) {
            const uint64_t q=ELF_BASE+((uint64_t)w*64+(unsigned)__builtin_ctzll(bits))*PAGE;
            uint64_t *e=slot(space,q);
            if(e && (*e&P)) *e|=NX;
        }
}
uint8_t *gu_rt_user_bytes(gu_address_space *space,uint64_t v,uint64_t n,int w) {
    if(!n || n>PAGE-(v&(PAGE-1))) return 0;
    return user(RT_SPACE v,w,0);
}
int gu_rt_code_span(gu_address_space *space,uint64_t v,uint64_t n) {
    if(!n || v>UINT64_MAX-n) return 0;
    for(uint64_t q=v&~(uint64_t)(PAGE-1);q<v+n;q+=PAGE)
        if(!user(RT_SPACE q,0,!gu_rt_step_page(space,q))) return 0;
    return 1;
}
#endif
int gu_rt_pages(GU_RT_PARAMS unsigned op,uint64_t addr,uint64_t n) {
    if(!n || n%PAGE || addr%PAGE || addr>UINT64_MAX-n) return 0;
    uint64_t end=addr+n;
    if(op==GU_VM_READONLY) {
#ifdef EIDOLON_RT_DEMAND
        if(!space->active_owner || !space->control_frames) return 0;
#endif
        if(addr<ELF_BASE || end>ELF_BASE+ELF_MAX) return 0;
        for(uint64_t q=addr;q<end;q+=PAGE)
            if(!slot(RT_SPACE q) || !(*slot(RT_SPACE q)&P) || !(*slot(RT_SPACE q)&NX)) return 0;
        for(uint64_t q=addr;q<end;q+=PAGE) *slot(RT_SPACE q)&=~(uint64_t)RW;
        return 1;
    }
    if(op!=GU_VM_MAP && op!=GU_VM_UNMAP) return 0;
#ifdef EIDOLON_RT_DEMAND
    if(!space->active_owner || !space->window_pd || addr<ANON_LOW || end>ANON_END) return 0;
    if(op==GU_VM_UNMAP) {
        backing_unmap(space,addr,end);
        if(space->demand)
            for(uint64_t q=addr;q<end;q+=PAGE) if(virtual_page(space,q)) {
                virtual_set(space,q,VIRTUAL_NONE);
                --space->reserved_pages;
            }
        return 1;
    }
    if(space->demand) {
        for(uint64_t q=addr;q<end;q+=PAGE) if(virtual_page(space,q)) return 0;
        for(uint64_t q=addr;q<end;q+=PAGE) virtual_set(space,q,VIRTUAL_RW);
        space->reserved_pages+=(unsigned)(n/PAGE);
        return 1;
    }
    if(n>GU_NATIVE_MAP_BATCH) return 0;
    for(uint64_t q=addr;q<end;q+=PAGE) {
        const uint64_t *entry=slot(RT_SPACE q);
        if(entry && *entry) return 0;
    }
    /* A batch spans at most two leaf tables; a refusal leaves none empty. */
    fp_pool *p=frame_seed_pool();
    if(!leaf_take(space,addr) || !leaf_take(space,end-1) ||
       !fp_take_many(p,space->active_owner,(unsigned)(n/PAGE),space->batch)) {
        leaf_drop_empty(space,addr);
        leaf_drop_empty(space,end-PAGE);
        return 0;
    }
    for(uint64_t q=addr,i=0;q<end;q+=PAGE,i++) {
        uint8_t *phys=fp_map(p,space->batch[i]);
        if(!phys) eidolon_park(); /* issued, owned, previously unmapped */
        space->spans_touched|=UINT32_C(1)<<frame_seed_span(space->batch[i].index);
        map(RT_SPACE q,phys,RW|NX);
        ++space->live_pages;
    }
    if(space->peak_pages<space->live_pages) space->peak_pages=space->live_pages;
#else
    if(addr<ANON_LOW || end>ANON_END) return 0;
    if(op==GU_VM_MAP) {
        for(uint64_t q=addr;q<end;q+=PAGE) if(*slot(RT_SPACE q)) return 0;
#ifndef EIDOLON_RT_REF
        /* Backings are separate, even if the virtual interval crosses
           the split. Never bulk-zero across the physical array boundary. */
        if(addr<ANON_HIGH) {
            uint64_t low_end=end<ANON_HIGH?end:ANON_HIGH;
            gu_zero_bytes(anon_low+(addr-ANON_LOW),(size_t)(low_end-addr));
        }
        if(end>ANON_HIGH) {
            uint64_t high_start=addr>ANON_HIGH?addr:ANON_HIGH;
            gu_zero_bytes(anon_high+(high_start-ANON_HIGH),(size_t)(end-high_start));
        }
#endif
        for(uint64_t q=addr;q<end;q+=PAGE) {
            uint8_t *p=q<ANON_HIGH?anon_low+(q-ANON_LOW):anon_high+(q-ANON_HIGH);
#ifdef EIDOLON_RT_REF
            gu_zero_bytes(p,PAGE);
#endif
            map(RT_SPACE q,p,RW|NX);
        }
    } else for(uint64_t q=addr;q<end;q+=PAGE) *slot(RT_SPACE q)=0;
#endif
    return 1;
}
