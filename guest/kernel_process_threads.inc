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
