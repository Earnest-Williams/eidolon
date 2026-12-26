#ifdef EIDOLON_LAUNCH_RESIDENT
#ifdef EIDOLON_AP_EXEC
_Static_assert(GU_LAUNCH_PERIOD_NS==CP_PERIOD_NS,"one accounting period");
#endif
/* A launch's request and output budgets are rates, not totals. Each
   accounting period renews the call window (launch.calls_per_period) and
   the output share (launch.output_per_period); a launch that has used
   its share waits for the next period and is not ended. Its time budget
   bounds the whole run. Resident launches keep their own per-period
   budgets (resident_ready), and a replay renews at every call (F7). */
static int launch_window(gu_sandbox *s) {
    launch_state *l=&s->launch;
    const uint64_t epoch=clk_monotonic_ns(&boot_clock)/GU_LAUNCH_PERIOD_NS;
    if(l->window_epoch!=epoch) {
        const unsigned rate=l->output_rate?l->output_rate:GU_CONSOLE_BYTES;
        l->window_epoch=epoch;
        s->call_count=0;
        s->output_budget=rate>l->output_debt?rate-l->output_debt:0;
        l->output_debt=rate>l->output_debt?0:l->output_debt-rate;
    }
    unsigned calls=l->calls_rate?l->calls_rate:WORKER_CALLS;
    if(calls>WORKER_CALLS) calls=WORKER_CALLS;
    if(s->call_count<calls && s->output_budget) {
        l->window_wait=0;
        return 1;
    }
    if(!l->window_wait++ && l->throttled!=UINT64_MAX) ++l->throttled;
    return 0;
}
static int launch_rated(const gu_sandbox *s) {
    return s->launch.active && !replay_active(s)
#ifdef EIDOLON_AP_EXEC
           && !s->launch.resident_ticks
#endif
        ;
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
        if(result->refused) {
            fault(sandbox,result->refused==AP_TIMER_BUDGET?"timeout":
                          result->refused==AP_CONTRACT?"core-contract":"ap-timer-unsupported");
            return WORKER_EXIT;
        }
        return WORKER_RESUME;
    }
#if defined(EIDOLON_RT_DEMAND) && defined(EIDOLON_AP_EXEC)
    /* Replay R4.4: a stepped sandbox runs one thread at a time, since
       stepping grants execute permission in page tables all its threads
       share. The boot processor runs one worker at a time; so wait while
       any application processor holds a slice of this sandbox. */
    if(sandbox->address_space.guard.stepped && worker_ap_thread(sandbox,0)) return WORKER_PENDING;
#endif
    if((slot || pool) && sandbox->launch.reserved_ticks &&
       (!sandbox->launch.cpu_left_ns || sandbox->launch.reserved_ticks>=sandbox->cpu_ticks))
        return WORKER_PENDING;
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
    /* Wait for the next period, before anything is reserved for this
       resume, unless the launch is out of time. */
    if(launch_rated(sandbox) && !launch_expired(sandbox) && !launch_window(sandbox)) return WORKER_PENDING;
#endif
    result->programmed=sandbox->cpu_ticks>UINT32_MAX?UINT32_MAX:(unsigned)sandbox->cpu_ticks;
#ifdef EIDOLON_LAUNCH_RESIDENT
    const int scheduled=sandbox->launch.managed;
    uint64_t cpu_start=0;
    if(scheduled) {
        if(launch_expired(sandbox) || (!sandbox->launch.cpu_left_ns
#ifdef EIDOLON_AP_EXEC
                                      && !sandbox->launch.resident_ticks
#endif
                                     )) {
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
        const uint64_t available=sandbox->cpu_ticks-sandbox->launch.reserved_ticks;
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
#ifdef EIDOLON_LAUNCH_RESIDENT
    /* Replay (R2): a call performed for real gets its logged result, or
       ends the replay as this machine's failure. */
    if(!replay_resume(sandbox,thread)) return WORKER_EXIT;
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
            serial_write("EIDOLON_NATIVE_AP_EXEC slot="); serial_hex_width(slot,2);
            /* A child says so: a program cannot name its core (replay R4). */
            if(sandbox->launch.root && sandbox->launch.root!=sandbox) serial_write(" child");
            serial_write("\n");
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
        uint64_t allotted=sandbox->launch.cpu_left_ns/CP_TICK_NS;
        if(sandbox->launch.resident_ticks) {
            const uint64_t now=clk_monotonic_ns(&boot_clock);
            const uint64_t boundary_ns=CP_PERIOD_NS-now%CP_PERIOD_NS;
            if(boundary_ns<1000u*CP_TICK_NS+2000 || now/CP_PERIOD_NS!=sandbox->launch.resident_epoch) {
                call_refund(sandbox);
                return WORKER_PENDING;
            }
            const uint64_t boundary=(boundary_ns-2000)/CP_TICK_NS;
            allotted=boundary<sandbox->cpu_ticks?boundary:sandbox->cpu_ticks;
        }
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
    worker_enter(sandbox,thread,cr3,0);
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
