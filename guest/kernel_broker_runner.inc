unsigned b_timer_trace[5];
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
    _Static_assert(sizeof(context.fx)==sizeof(t->fx),"broker vector state");
    clear(&context,sizeof(context));
    bytes(&context.regs,&t->frame,sizeof(t->frame));
    bytes(context.fx,t->fx,sizeof(t->fx));
    context.fs_base=0;
    const unsigned before=timer_pending_bits();
    apic[0x320/4]=64;
    /* The supervisor supplies the remaining time for this input/request.
       On expiry, drain the physical timer before switching tasks. */
    unsigned ticks=*remaining,stale=0;
    int expired=0;
    for(;;) {
        const unsigned armed=ticks;
        apic[0x380/4]=ticks;
        const unsigned armed_read=apic[0x390/4];
        gu_resume(&context,(uintptr_t)pml4);
        ticks=apic[0x390/4];
        apic[0x380/4]=0;
        b_timer_trace[0]=armed; b_timer_trace[1]=armed_read; b_timer_trace[2]=ticks;
        b_timer_trace[3]=before; b_timer_trace[4]=(unsigned)context.regs.vec;
        if(context.regs.vec==64) {
            apic[0xb0/4]=0;
            if(!expired && stale<TIMER_STALE_MAX &&
               timer_stale("broker",ticks,armed,armed_read,before)) { ++stale; continue; }
            expired=1; break;
        }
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
