#ifdef EIDOLON_AP_EXEC
enum { AP_TIMER_UNAVAILABLE=1, AP_TIMER_BUDGET, AP_CONTRACT };
typedef struct {
    gu_cpu_context cpu;
    gu_sandbox *owner;
    gu_thread *thread;
    uint64_t cr3, submitted, reserved_ns;
    worker_slice result;
    unsigned initialized, executing, stop, slot, last_pool, recalling, offline, stall_test, fast_allowance;
    unsigned contract, contract_reported; /* 1 the core shows machine_target, 2 it does not */
    machine_view view;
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
        job->contract=machine_apply(&machine_target,&job->view)?1:2;
        job->initialized=1;
    }
    if(job->contract!=1) {
        job->result.remaining=job->result.programmed;
        job->result.refused=AP_CONTRACT;
        return;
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
    worker_enter(job->owner,job->thread,job->cr3,1);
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
    if(job->contract && !job->contract_reported) {
        job->contract_reported=1;
        worker_line_end(s);
        serial_write("EIDOLON_AP_CONTRACT slot="); serial_hex_width(job->slot,2);
        serial_write(job->contract==1?" match cr4=":" mismatch cr4="); serial_hex(job->view.cr4);
        serial_write(" xcr0="); serial_hex(job->view.xcr0); serial_write("\n");
    }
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
