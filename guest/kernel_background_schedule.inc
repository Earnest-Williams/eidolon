typedef struct {
    gu_sandbox sandbox;
    gu_thread thread;
    uint64_t id,generation,kept_id;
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
    root->id=root->kept_id=0;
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
#ifdef EIDOLON_MODEL_LINK
    model_pump();
#endif
    pool_recall();
    unsigned tried=0;
    int next=BACKGROUND_NONE;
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
        if(next==BACKGROUND_NONE) next=BACKGROUND_WAIT;
        detached_root *root=&background[chosen];
        const int outcome=process_tick(&root->sandbox,&root->thread,&root->cursor);
        if(outcome<0) background_finish(root);
        else if(outcome==PROCESS_IMMEDIATE) next=BACKGROUND_READY;
    }
#if defined(EIDOLON_MODEL_LINK) && defined(EIDOLON_CONVERSATION)
    if(next==BACKGROUND_NONE && model_initialized && irq_ready) next=BACKGROUND_WAIT;
#endif
    background_cursor=(background_cursor+1)%DETACHED_ROOTS;
    return next;
}
