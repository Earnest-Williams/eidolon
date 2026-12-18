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
    sandbox->thread_serial=0;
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
