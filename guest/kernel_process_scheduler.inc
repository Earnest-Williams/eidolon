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
       !request->time_ms || request->time_ms>limits.value[LIM_MAX] || request->memory_bytes>limits.value[LIM_MEMORY_MAX] ||
       request->memory_bytes%PAGE || request->memory_bytes>p->memory_bytes ||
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
    l->policy_revision=limits.revision;
    l->memory_bytes=request->memory_bytes;
    l->deadline_ns=now+cpu;
    l->cpu_left_ns=cpu;
    l->frame_parent=gu_rt_backing_owner(&parent->address_space);
    l->granted=request->capabilities|(l->nfiles?GU_CAP_FILE_READ:0);
    l->active=l->managed=1;
    l->root=p->root;
    l->calls_rate=p->calls_rate;
    l->output_rate=p->output_rate;
    l->cpu_mode=p->cpu_mode;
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
    } else if(op==GU_CHILD_WAIT && regs->rsi<=LIMIT_DURATION_MAX) {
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
#if defined(EIDOLON_MODEL_LINK) && defined(EIDOLON_AP_EXEC)
    if(!model_thread_ready(s,thread)) return 0;
#endif
    if(launch_expired(s)) return 1;
#if defined(EIDOLON_CONVERSATION) && defined(EIDOLON_AP_EXEC)
    if(thread->conversation_poll_until) {
        if(clk_monotonic_ns(&boot_clock)<thread->conversation_poll_until) return 0;
        thread->conversation_poll_until=0;
    }
#endif
#ifdef EIDOLON_HOST_TOOLS
    if(thread->tool_poll_until) {
        if(clk_monotonic_ns(&boot_clock)<thread->tool_poll_until) return 0;
        thread->tool_poll_until=0;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    if(thread->input_op) {
        if(thread->input_op!=GU_KEY || clk_monotonic_ns(&boot_clock)<thread->input_until) return 0;
        thread->input_op=0;
        REPLAY_DEFERRED(thread,REPLAY_KEY_EXPIRED);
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
        REPLAY_DEFERRED(thread,REPLAY_CHILD);
    }
#ifdef EIDOLON_AP_EXEC
    if(l->resident_ticks) return resident_ready(s,clk_monotonic_ns(&boot_clock));
#endif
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
enum { PROCESS_IMMEDIATE=2 };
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
        if(outcome==WORKER_BACKED) return PROCESS_IMMEDIATE;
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
