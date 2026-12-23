/* Replay F1: CR4.TSD makes rdtsc and rdtscp fault in ring 3. The length
   of the instruction at rip if it is one of them, read through the
   thread's own page tables, else 0. */
static unsigned counter_instruction(gu_sandbox *sandbox,uint64_t cr3,uint64_t rip) {
    (void)sandbox;
    /* The core fetched from rip's page to fault there, so it is mapped and
       executable; bytes on the next page need the address space's word. */
#ifdef EIDOLON_GUEST_LUAU
    const uint64_t left=PAGE-(rip&(PAGE-1));
    const int two=left>=2 || gu_rt_span(SPACE_ARGS(sandbox) rip,2,GU_PERM_EXEC);
    const int three=two && (left>=3 || gu_rt_span(SPACE_ARGS(sandbox) rip,3,GU_PERM_EXEC));
#else
    const int two=rip>=GU_CODE && rip-GU_CODE<=sizeof(code)-2;
    const int three=two && rip-GU_CODE<=sizeof(code)-3;
#endif
    if(!two) return 0;
    uint8_t b[3]={0,0,0};
    uint64_t kernel;
    __asm__ volatile("mov %%cr3,%0; mov %1,%%cr3":"=&r"(kernel):"r"(cr3):"memory");
    const volatile uint8_t *at=(const volatile uint8_t *)(uintptr_t)rip;
    b[0]=at[0]; b[1]=at[1];
    if(three) b[2]=at[2];
    __asm__ volatile("mov %0,%%cr3"::"r"(kernel):"memory");
    if(b[0]==0x0f && b[1]==0x31) return 2;
    if(three && b[0]==0x0f && b[1]==0x01 && b[2]==0xf9) return 3;
    return 0;
}
#ifdef EIDOLON_RT_DEMAND
/* Replay R4: the guard. A breakpoint fires before an instruction runs,
   and only where execution really begins. Decode from rip: cpuid is
   answered from the virtual profile and skipped; rdrand, rdseed, rdpid
   and xbegin end the program, as on a CPU that lacks them; anything else
   (which the scan never marks) runs once with RF set. */
enum { GUARD_PASS, GUARD_ANSWERED, GUARD_INVALID, GUARD_BYTES=15 };
static int guard_is_prefix(uint8_t b) {
    return b==0x26 || b==0x2e || b==0x36 || b==0x3e || b==0x64 || b==0x65 || b==0x66 ||
           b==0x67 || b==0xf0 || b==0xf2 || b==0xf3 || (b>=0x40 && b<=0x4f);
}
static unsigned guard_fetch(gu_sandbox *sandbox,uint64_t cr3,uint64_t rip,uint8_t *b) {
    /* The core fetched rip's page; the next needs the address space's word. */
    const uint64_t left=PAGE-(rip&(PAGE-1));
    unsigned n=left<GUARD_BYTES?(unsigned)left:GUARD_BYTES;
    if(n<GUARD_BYTES && gu_rt_span(&sandbox->address_space,rip+n,GUARD_BYTES-n,GU_PERM_EXEC)) n=GUARD_BYTES;
    uint64_t kernel;
    __asm__ volatile("mov %%cr3,%0; mov %1,%%cr3":"=&r"(kernel):"r"(cr3):"memory");
    const volatile uint8_t *at=(const volatile uint8_t *)(uintptr_t)rip;
    for(unsigned i=0;i<n;i++) b[i]=at[i];
    __asm__ volatile("mov %0,%%cr3"::"r"(kernel):"memory");
    return n;
}
/* The virtual profile, answered to every stored launch: one table, built
   once on the boot processor, with nothing that differs by core. The
   vendor, signature and the features a program may use pass through from
   the CPU; APIC and topology detail, rdrand, rdseed, rdpid, TSX, the
   hypervisor bit, monitor/wait, performance counters and rdtscp do not.
   Leaves not listed, and subleaves other than those shown, read as zeros.
   docs/native-replay.md, "The virtual profile as built". */
enum { GUARD_LEAF1_ECX=(1u<<0)|(1u<<1)|(1u<<9)|(1u<<12)|(1u<<13)|(1u<<19)|(1u<<20)|(1u<<22)|
                       (1u<<23)|(1u<<25)|(1u<<26)|(1u<<27)|(1u<<28)|(1u<<29),
       GUARD_LEAF1_EDX=(1u<<0)|(1u<<4)|(1u<<8)|(1u<<15)|(1u<<19)|(1u<<23)|(1u<<24)|(1u<<25)|(1u<<26),
       GUARD_LEAF7_EBX=(1u<<3)|(1u<<5)|(1u<<8)|(1u<<9)|(1u<<19)|(1u<<29),
       GUARD_EXT1_ECX=(1u<<0)|(1u<<5), GUARD_EXT1_EDX=(1u<<20)|(1u<<29),
       GUARD_LEAVES=7 };
static const uint32_t guard_leaf_ids[GUARD_LEAVES][2]={
    {0,0},{1,0},{7,0},{0xd,0},{0xd,1},{0x80000000u,0},{0x80000001u,0}};
static uint32_t guard_table[GUARD_LEAVES][4];
static int guard_table_ready;
static void guard_native(uint32_t leaf,uint32_t sub,uint32_t r[4]) {
    __asm__ volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(leaf),"c"(sub));
}
static void guard_profile(void) {
    uint32_t r[4];
    guard_native(0,0,r);
    const uint32_t top=r[0];
    const uint32_t served=top>=0xd?0xd:top>=7?7:1;
    guard_table[0][0]=served; guard_table[0][1]=r[1]; guard_table[0][2]=r[2]; guard_table[0][3]=r[3];
    guard_native(1,0,r);
    guard_table[1][0]=r[0];
    guard_table[1][1]=(r[1]&0xff00u)|(1u<<16);
    guard_table[1][2]=r[2]&GUARD_LEAF1_ECX;
    guard_table[1][3]=r[3]&GUARD_LEAF1_EDX;
    if(top>=7) { guard_native(7,0,r); guard_table[2][1]=r[1]&GUARD_LEAF7_EBX; }
    if(top>=0xd && (guard_table[1][2]&(1u<<26))) {
        guard_native(0xd,0,r);
        for(unsigned k=0;k<4;k++) guard_table[3][k]=r[k];
        guard_native(0xd,1,r);
        guard_table[4][0]=r[0]&1u; /* XSAVEOPT */
    }
    guard_native(0x80000000u,0,r);
    const uint32_t ext=r[0];
    guard_table[5][0]=ext>=0x80000001u?0x80000001u:0x80000000u;
    if(ext>=0x80000001u) {
        guard_native(0x80000001u,0,r);
        guard_table[6][2]=r[2]&GUARD_EXT1_ECX;
        guard_table[6][3]=r[3]&GUARD_EXT1_EDX;
    }
    guard_table_ready=1;
}
static void guard_cpuid(struct frame *f) {
    if(!guard_table_ready) guard_profile();
    const uint32_t leaf=(uint32_t)f->rax, sub=(uint32_t)f->rcx;
    uint32_t r[4]={0,0,0,0};
    for(unsigned i=0;i<GUARD_LEAVES;i++) {
        const int subleaves=guard_leaf_ids[i][0]==7 || guard_leaf_ids[i][0]==0xd;
        if(guard_leaf_ids[i][0]==leaf && (!subleaves || guard_leaf_ids[i][1]==sub)) {
            for(unsigned k=0;k<4;k++) r[k]=guard_table[i][k];
            break;
        }
    }
    f->rax=r[0]; f->rbx=r[1]; f->rcx=r[2]; f->rdx=r[3];
}
static unsigned guard_hit(gu_sandbox *sandbox,uint64_t cr3,struct frame *r) {
    uint8_t b[GUARD_BYTES];
    const unsigned n=guard_fetch(sandbox,cr3,r->rip,b);
    unsigned i=0, locked=0;
    while(i<n && guard_is_prefix(b[i])) locked|=b[i++]==0xf0;
    if(i+1<n && b[i]==0x0f && b[i+1]==0xa2) {
        if(locked) return GUARD_INVALID;
        guard_cpuid(r);
        r->rip+=i+2;
        return GUARD_ANSWERED;
    }
    if(i+2<n && b[i]==0x0f && b[i+1]==0xc7 && b[i+2]>>6==3 && ((b[i+2]>>3)&7)>=6) return GUARD_INVALID;
    if(i+1<n && b[i]==0xc7 && b[i+1]==0xf8) return GUARD_INVALID;
    return GUARD_PASS;
}
#endif
static int worker_step(gu_sandbox *sandbox,gu_thread *thread,const gu_health *health) {
    struct frame *regs=&thread->regs;
#ifdef EIDOLON_RT_DEMAND
    gu_mail *m=thread->mail_snapshot;
    const uint64_t worker_cr3=gu_rt_cr3(&sandbox->address_space);
#else
    gu_mail *m=(gu_mail *)(void *)mail;
    const uint64_t worker_cr3=(uintptr_t)pml4;
#endif
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    gu_event *event=(gu_event *)(void *)personality_event;
#endif
    worker_slice result;
    const int entered=worker_hardware_step(sandbox,thread,worker_cr3,&result);
    if(entered!=WORKER_RESUME) return entered;
    if(result.remaining>result.programmed || (!result.charged && result.programmed>sandbox->cpu_ticks))
        eidolon_park();
    thread->slice_ticks=result.remaining;
    if(!result.charged) sandbox->cpu_ticks-=result.programmed-result.remaining;
#ifdef EIDOLON_LAUNCH_RESIDENT
    const int scheduled=sandbox->launch.managed;
#ifdef EIDOLON_AP_EXEC
    const unsigned resident=sandbox->launch.resident_ticks;
    if(resident) {
        const unsigned used=resident-sandbox->cpu_ticks;
        if(used>sandbox->launch.resident_peak) sandbox->launch.resident_peak=used;
        if(regs->vec==128 && sandbox->launch.resident_calls!=UINT64_MAX) ++sandbox->launch.resident_calls;
    } else
#endif
    if(scheduled && !result.charged) {
        uint64_t *left=&sandbox->launch.cpu_left_ns;
        *left=result.elapsed_ns<*left?*left-result.elapsed_ns:0;
    }
#endif
    if(regs->vec==64) {
#ifdef EIDOLON_AP_EXEC
        if(resident) {
            call_refund(sandbox);
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(scheduled && sandbox->cpu_ticks && sandbox->launch.cpu_left_ns && !launch_expired(sandbox)) {
            call_refund(sandbox);
            return WORKER_RESUME;
        }
        if(!scheduled && sandbox->launch.active && !launch_expired(sandbox)) {
            /* An unscheduled launch's slice ran out, not its budget: its
               deadline bounds it (--time), and input renews nothing. */
            sandbox->cpu_ticks=WORKER_TICKS;
            call_refund(sandbox);
            return WORKER_RESUME;
        }
#endif
        fault(sandbox,launch_expired(sandbox)?"timeout":"timer"); return 0;
    }
    /* Consume an expired interrupt before allowing another worker. */
    if(
#ifdef EIDOLON_AP_EXEC
       ((sandbox->launch.ap_slot || worker_pool(sandbox))?(regs->vec==255 || regs->vec==IRQ_AP_PREEMPT):
#endif
       gk_irq_exit(regs->vec)
#ifdef EIDOLON_AP_EXEC
       )
#endif
    ) {
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        /* Not a request: do not charge it against the call budget. */
        call_refund(sandbox);
#ifdef EIDOLON_AP_EXEC
        if(resident) return WORKER_RESUME;
#endif
        if(!sandbox->cpu_ticks) sandbox->cpu_ticks=1;
        return WORKER_RESUME;
    }
    if(launch_expired(sandbox)
#ifdef EIDOLON_LAUNCH_RESIDENT
       || (scheduled && !sandbox->launch.cpu_left_ns
#ifdef EIDOLON_AP_EXEC
           && !resident
#endif
          )
#endif
    ) { fault(sandbox,"timeout"); return 0; }
#ifdef EIDOLON_AP_EXEC
    if(!resident)
#endif
    if(!sandbox->cpu_ticks) { sandbox->cpu_ticks=1; return WORKER_RESUME; }
#ifdef EIDOLON_RT_DEMAND
    if(regs->vec==1 && (thread->guard_dr6&0xf) && sandbox->address_space.guard.klass==GU_GUARD_GUARDED) {
        const unsigned hit=guard_hit(sandbox,worker_cr3,regs);
        call_refund(sandbox); /* an instruction, not a request */
        if(hit==GUARD_INVALID) { fault(sandbox,"invalid-instruction"); return 0; }
        if(hit==GUARD_PASS) regs->flags|=UINT64_C(1)<<16;
        return WORKER_RESUME;
    }
#endif
    if(regs->vec==13 && !regs->error) {
        const unsigned length=counter_instruction(sandbox,worker_cr3,regs->rip);
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(length && replay_active(sandbox)) {
            call_refund(sandbox);
            return replay_counter(sandbox,thread)?WORKER_RESUME:0;
        }
#endif
        if(length) {
            /* With the clock grant the counter is the monotonic clock in
               nanoseconds; without it, the thread's count of readings. */
            uint64_t value=0;
#ifdef EIDOLON_GUEST_NATIVE
            if(!health && LAUNCH_ALLOWED(sandbox,GU_CAP_CLOCK) && boot_clock.calibrated)
                value=clk_monotonic_ns(&boot_clock);
#endif
            if(!value) value=++thread->tsc_reads;
            regs->rax=(uint32_t)value; regs->rdx=value>>32;
            if(length==3) regs->rcx=0;
            regs->rip+=length;
            call_refund(sandbox); /* an instruction, not a request */
            return WORKER_RESUME;
        }
    }
#if defined(EIDOLON_GUEST_LUAU) && !defined(EIDOLON_GUEST_NATIVE)
    /* Deliver an admissible user exception without interpreting its
       opcode or deciding what the trapped registers mean. */
    if(regs->vec==6 && !thread->handling && gu_rt_span(SPACE_ARGS(sandbox) regs->rip,1,GU_PERM_EXEC)) {
        bytes(&thread->saved_exception,regs,sizeof(thread->saved_exception));
        bytes(&event->trapped,&thread->saved_exception,sizeof(thread->saved_exception));
        regs->rip=GU_PERSONALITY_CODE;
        regs->rsp=GU_PERSONALITY_STACK+GU_PERSONALITY_STACK_BYTES-8;
        regs->flags=0x202;
        event->kind=thread->handling=GU_EVENT_EXCEPTION;
        return WORKER_RESUME;
    }
    if(thread->handling && regs->vec==128) {
        uint64_t op=regs->rax,a=regs->rdi,b=regs->rsi,c=regs->rdx;
        const uint64_t ip=regs->rip;
        if(ip<=GU_PERSONALITY_CODE || ip>=GU_PERSONALITY_CODE+sizeof(personality_code)) {
            fault(sandbox,"event-context"); return 0;
        }
        if(op==GU_EVENT_LAUNCH && thread->handling==GU_EVENT_STARTUP) {
            if(a<GU_STACK || a>=GU_STACK+GU_RUNTIME_STACK || a%16) {
                fault(sandbox,"event-stack"); return 0;
            }
            clear(regs,sizeof(*regs));
            regs->rip=thread->image_entry; regs->rsp=a;
            regs->cs=0x23; regs->ss=0x1b; regs->flags=0x202;
            thread->handling=0;
            return WORKER_RESUME;
        }
        if(op==GU_EVENT_EXIT) {
            if(a || thread->handling!=GU_EVENT_EXCEPTION) { fault(sandbox,"runtime-error"); return 0; }
            if(health) return sandbox->health_init!=0;
            done(sandbox); return 0;
        }
        if(op==GU_EVENT_DONE && thread->handling==GU_EVENT_EXCEPTION) {
            if(!gu_rt_span(SPACE_ARGS(sandbox) event->next,1,GU_PERM_EXEC)) { fault(sandbox,"event-resume"); return 0; }
            bytes(regs,&thread->saved_exception,sizeof(thread->saved_exception));
            regs->rax=event->value; regs->rip=event->next;
            regs->rcx=event->clobber0; regs->r11=event->clobber1;
            thread->handling=0;
            return WORKER_RESUME;
        }
        if(op==GU_EVENT_REFUSE && thread->handling==GU_EVENT_EXCEPTION) {
            bytes(regs,&thread->saved_exception,sizeof(thread->saved_exception));
            thread->handling=0; /* report the original exception */
        } else if(op==GU_VM_QUERY) {
            regs->rax=c<=3 && gu_rt_span(SPACE_ARGS(sandbox) a,b,(unsigned)c);
            return WORKER_RESUME;
        } else if(op==GU_VM_MAP || op==GU_VM_UNMAP || op==GU_VM_READONLY) {
            regs->rax=gu_rt_pages(SPACE_ARGS(sandbox) (unsigned)op,a,b);
            return WORKER_RESUME;
        } else if(op==GU_VM_TLS) {
            regs->rax=0;
            if(!thread->fs_base && gu_rt_span(SPACE_ARGS(sandbox) a,1,GU_PERM_WRITE)) { thread->fs_base=a; regs->rax=1; }
            return WORKER_RESUME;
        } else if(op!=GU_OUTPUT) {
            fault(sandbox,"event-operation"); return 0;
        }
    }
#endif
    if(regs->vec!=128) {
        const uint64_t address=result.address;
        if(regs->vec==14) {
#ifdef EIDOLON_RT_DEMAND
            const unsigned memory=gu_rt_fault(&sandbox->address_space,address,regs->error);
            if(memory==GU_RT_FAULT_RETRY) {
#ifdef EIDOLON_AP_EXEC
                if(resident) {
                    if(sandbox->launch.resident_faults!=UINT64_MAX) ++sandbox->launch.resident_faults;
                } else
#endif
                    call_refund(sandbox);
                return WORKER_BACKED;
            }
            if(memory==GU_RT_FAULT_OOM) { fault(sandbox,"out-of-memory"); return WORKER_EXIT; }
#endif
            const uint64_t guard=
#ifdef EIDOLON_RT_DEMAND
                thread->mail_index?GU_THREAD_BASE+(thread->mail_index-1)*GU_THREAD_STRIDE+
                    (GU_THREAD_STACK_FIRST-1)*PAGE:
#endif
                GU_STACK-PAGE;
            if(address>=guard && address<guard+PAGE) {
                fault(sandbox,"stack-overflow"); return 0;
            }
        }
        worker_line_end(sandbox);
        sandbox_discard(sandbox);
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) {
            sandbox->launch.reason="trap";
            sandbox->launch.fault_address=regs->vec==14?address:0;
        }
#endif
        KLOG_BEGIN(LOG_KERNEL,LOG_ERROR);
        serial_write("EIDOLON_GUEST_REVOKED fault=");
        serial_hex_width(regs->vec,2); serial_write(" error=");
        serial_hex_width(regs->error,4); serial_write(" rip="); serial_hex(regs->rip);
        if(regs->vec==14) { serial_write(" cr2="); serial_hex(address); }
        serial_write("\n");
        KLOG_END();
        return 0;
    }
    uint64_t op=regs->rax;
#ifdef EIDOLON_REPLAY_CHECK
    if(op==GU_REPLAY_BREAK) { replay_break(sandbox,regs,thread,worker_cr3); return WORKER_RESUME; }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
    /* Replay (R2): the log answers, or says to run the call for real. */
    if(replay_active(sandbox)) {
        const int answer=replay_call(sandbox,thread);
        if(answer!=RP_PERFORM) return answer;
    }
#if EIDOLON_LAUNCH_TEST
    if(op==GU_TEST_LEAK) { regs->rax=__builtin_ia32_rdtsc(); return WORKER_RESUME; }
#endif
#endif
#ifdef EIDOLON_RT_DEMAND
    if(op==GU_LINE || op==GU_PASTE_LINE || op==GU_HEALTH_INIT || op==GU_CLOCK ||
       op==GU_RANDOM || op==GU_KEY || op==GU_OUTPUT || op==GU_SERVICE
#ifdef EIDOLON_LAUNCH_RESIDENT
       || op==GU_CAP_READ || (op>=GU_SPAWN && op<=GU_CHILD_CLOSE)
       || op==GU_DIR_ENTRY || op==GU_DIR_OPEN || op==GU_CAP_WRITE
#ifdef EIDOLON_MODEL_LINK
#ifdef EIDOLON_HOST_TOOLS
       || op==GU_TOOL_SUBMIT || op==GU_TOOL_READ
#endif
       || op==GU_MODEL_COMPLETE || op==GU_MODEL_READ
#endif
#ifdef EIDOLON_CONVERSATION
       || op==GU_CONVERSATION_OPEN || op==GU_CONVERSATION_APPEND || op==GU_CONVERSATION_READ
#endif
#ifdef EIDOLON_BUILD_HANDOFF
       || op==GU_HANDOFF_APPEND || op==GU_HANDOFF_SEAL
#endif
#endif
    ) {
        gu_rt_mail_copy(SPACE_ARGS(sandbox) thread->mail_index,m,0);
        thread->mail_pending=1;
    }
#endif
    regs->rax=0;
#ifdef EIDOLON_GUEST_NATIVE
    if(op==GU_MODEL_AVAILABLE) {
#ifdef EIDOLON_MODEL_LINK
        regs->rax=!health && model_permitted(sandbox);
#endif
        return WORKER_RESUME;
    }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
#ifdef EIDOLON_AP_EXEC
    if(op==GU_JOB_START) {
        regs->rax=(!health && sandbox->launch.active && sandbox->launch.resident_ticks)?
            sandbox->launch.job_start_count:GU_JOB_NOT_KEPT;
        return WORKER_RESUME;
    }
#endif
    if(op==GU_THREAD_START) {
        if(sandbox->launch.active && (sandbox->launch.granted&GU_CAP_THREADS))
            regs->rax=process_thread_start(sandbox,regs);
        return WORKER_RESUME;
    }
    if(op==GU_THREAD_EXIT) {
        if(thread->mail_index) return WORKER_THREAD_EXIT;
        return WORKER_RESUME;
    }
    if(op>=GU_SPAWN && op<=GU_CHILD_CLOSE) {
        if(sandbox->launch.active && sandbox->launch.managed) process_request(sandbox,thread,op,m);
        return WORKER_RESUME;
    }
#endif
    if(op==GU_LINE
#if defined(EIDOLON_GUEST_LUAU) && defined(EIDOLON_GUEST_NATIVE)
       || op==GU_PASTE_LINE
#endif
    ) {
        if(health) { fault(sandbox,"health-interactive"); return 0; }
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_INPUT)) {
            launch_denied(sandbox,"input","input");
            regs->rax=GU_LINE_REJECTED(GU_LINE_BYTES);
            return WORKER_RESUME;
        }
#ifdef EIDOLON_AP_EXEC
        if(sandbox->launch.detached) {
            thread->input_op=(unsigned)op;
            worker_line_end(sandbox);
            serial_write("EIDOLON_JOB_INPUT line requested\n");
            return WORKER_RESUME;
        }
#endif
        if(scheduled && process_has_peers(sandbox)) {
            regs->rax=GU_LINE_REJECTED(GU_LINE_BYTES);
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        sandbox->package_source.view=0;
#endif
        const int paste=op==GU_PASTE_LINE;
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=sandbox->launch.active?sandbox->launch.deadline_ns:0;
#endif
        regs->rax=line((char *)m->q.bytes,paste?EI_DATA:GU_LINE_BYTES,console_echo,paste,paste?0:line_prompt(regs->rdi));
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=0;
#endif
        sandbox->output_mid_line=0; /* the editor ends the input row itself */
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        sandbox->cpu_ticks=WORKER_TICKS;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!launch_rated(sandbox)) /* a launch's budgets renew by period */
#endif
        { sandbox->call_count=0; sandbox->output_budget=GU_CONSOLE_BYTES; }
#ifdef EIDOLON_GUEST_NATIVE
        /* Fresh per-input work for the embedded runtime. A launch is
           limited by live memory instead, which input cannot reset. */
        sandbox->map_budget=GU_NATIVE_MAP_BUDGET;
#endif
    }
#ifdef EIDOLON_GUEST_LUAU
    else if(op==GU_HEALTH_INIT) {
        if(health) {
            if(sandbox->health_init++) { fault(sandbox,"health-restart"); return 0; }
            bytes(&m->health,health,sizeof(*health));
            regs->rax=1;
        }
    }
    else if(op==GU_BUDGET) regs->rax=sandbox->cpu_ticks;
#ifdef EIDOLON_GUEST_NATIVE
    else if(op==GU_CLOCK) {
        gu_time t={0,0};
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_CLOCK)) {
            launch_denied(sandbox,"clock","clock");
            return WORKER_RESUME;
        }
#endif
        if(health) { /* package health checks stay independent of time */ }
        else if(regs->rdi==GU_CLOCK_MONOTONIC && boot_clock.calibrated) {
            const uint64_t ns=clk_monotonic_ns(&boot_clock);
            t.seconds=(int64_t)(ns/UINT64_C(1000000000));
            t.nanoseconds=(uint32_t)(ns%UINT64_C(1000000000));
            regs->rax=1;
        } else if(regs->rdi==GU_CLOCK_WALL)
            regs->rax=(uint64_t)clk_wall(&boot_clock,&t.seconds,&t.nanoseconds);
        _Static_assert(sizeof(t)<=sizeof(m->q.bytes),"clock reply fits the mailbox");
        bytes(m->q.bytes,&t,sizeof(t));
    } else if(op==GU_RANDOM) {
        const uint64_t n=regs->rdi;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_RANDOM)) {
            launch_denied(sandbox,"random","random");
            return WORKER_RESUME;
        }
#endif
        if(!health && n<=GU_RANDOM_MAX && ent_fill(&boot_entropy,m->q.bytes,(size_t)n)==ENT_OK)
            regs->rax=1;
    } else if(op==GU_PUBLISH) {
        int answered;
        regs->rax=(uint64_t)shell_publish(sandbox,health,&answered);
        /* An answer is input, like a line: renew the per-input budgets.
           A refusal asked nobody, so it renews nothing; otherwise a
           program could loop on refusals to escape every budget. */
        if(answered) {
            sandbox->cpu_ticks=WORKER_TICKS;
            sandbox->call_count=0;
            sandbox->output_budget=GU_CONSOLE_BYTES;
        }
    } else if(op==GU_KEY && !health) {
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_INPUT)) {
            launch_denied(sandbox,"key","input");
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=sandbox->launch.active?sandbox->launch.deadline_ns:0;
#endif
#ifdef EIDOLON_AP_EXEC
        if(sandbox->launch.detached) {
            launch_state *l=&sandbox->launch;
            if(regs->rdi==GU_KEY_LAYOUT) regs->rax=console_layout()==KBD_UK;
            else if(regs->rdi==GU_KEY_CAPTURE) {
                l->virtual_capture=regs->rsi!=0;
                l->queued_key=0;
                regs->rax=1;
            } else if(regs->rdi==GU_KEY_NEXT && l->virtual_capture && regs->rsi<=GU_KEY_WAIT_MAX) {
                if(l->queued_key) {
                    bytes(m->q.bytes,&l->virtual_key,sizeof(l->virtual_key));
                    l->queued_key=0;
                    regs->rax=1;
                } else if(regs->rsi) {
                    const uint64_t now=clk_monotonic_ns(&boot_clock);
                    const uint64_t span=regs->rsi*UINT64_C(1000000);
                    thread->input_until=(now<l->deadline_ns && span<l->deadline_ns-now)?
                        now+span:l->deadline_ns;
                    thread->input_op=GU_KEY;
                }
            }
            sandbox->input_deadline_ns=0;
            return WORKER_RESUME;
        }
#endif
        uint64_t key_arg=regs->rsi;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(scheduled && regs->rdi==GU_KEY_NEXT && process_has_peers(sandbox)) key_arg=0;
#endif
        regs->rax=key_call(sandbox,regs->rdi,key_arg,m->q.bytes);
#ifdef EIDOLON_LAUNCH_RESIDENT
        sandbox->input_deadline_ns=0;
#endif
        if(launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
    }
    else if(op==GU_VM_QUERY) {
        uint64_t perm=regs->rdx;
        regs->rax=perm<=3 && gu_rt_span(SPACE_ARGS(sandbox) regs->rdi,regs->rsi,(unsigned)perm);
    } else if(op==GU_VM_MAP || op==GU_VM_MAP_REQUIRED) {
        const uint64_t n=regs->rsi;
        if(op==GU_VM_MAP_REQUIRED && launch_storage_session(sandbox)) return WORKER_RESUME;
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) {
            const gu_address_space *space=&sandbox->address_space;
            const uint64_t reserved=(uint64_t)(space->reserved_pages+gu_rt_thread_frames(space))*PAGE;
            if(n>sandbox->launch.memory_bytes || reserved>sandbox->launch.memory_bytes-n)
                ++sandbox->launch.maps_denied;
            else if(gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_MAP,regs->rdi,n)) regs->rax=1;
        } else
#endif
        if(n<=GU_NATIVE_MAP_BATCH && n<=sandbox->map_budget && gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_MAP,regs->rdi,n)) {
            sandbox->map_budget-=n;
            regs->rax=1;
        }
        if(op==GU_VM_MAP_REQUIRED && !regs->rax) {
            fault(sandbox,"out-of-memory"); return WORKER_EXIT;
        }
    } else if(op==GU_VM_UNMAP) {
        regs->rax=gu_rt_pages(SPACE_ARGS(sandbox) GU_VM_UNMAP,regs->rdi,regs->rsi);
    }
#endif
#endif
    else if(op==GU_OUTPUT) {
        unsigned n=m->q.n;
#ifdef EIDOLON_AP_EXEC
        if(resident && n<=EI_DATA && n>sandbox->output_budget) { regs->rax=1; return WORKER_RESUME; }
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(n<=EI_DATA && n>sandbox->output_budget && launch_rated(sandbox)) {
            /* Rated: the write is made, the excess repaid next period. */
            sandbox->launch.output_debt+=n-sandbox->output_budget;
            sandbox->output_budget=n;
        }
#endif
        if(n>EI_DATA || n>sandbox->output_budget) { fault(sandbox,"output-limit"); return 0; }
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(!LAUNCH_ALLOWED(sandbox,GU_CAP_CONSOLE)) {
            launch_denied(sandbox,"output","console");
            regs->rax=1; /* GU_OUTPUT reports failure as nonzero */
            return WORKER_RESUME;
        }
#endif
        sandbox->output_budget-=n;
        for(unsigned i=0;i<n;i++) {
            unsigned c=m->q.bytes[i];
            const uint8_t safe=c=='\n'||c=='\t'||(c>=32 && c<127)?(uint8_t)c:(uint8_t)'?';
#ifdef EIDOLON_AP_EXEC
            if(sandbox->launch.detached) {
                launch_state *l=&sandbox->launch;
                if(c!='\n') l->out_line[l->out_line_n++]=safe;
                if((c=='\n' || l->out_line_n==sizeof(l->out_line)) && !worker_output_line(sandbox)) {
                    regs->rax=1; break;
                }
                continue;
            }
#endif
            if(!serial_put_checked(safe)) { regs->rax=1; break; }
            sandbox->output_mid_line=c!='\n';
        }
#ifdef EIDOLON_LAUNCH_RESIDENT
    } else if(op==GU_CAP_READ) {
        regs->rax=launch_read(sandbox,regs->rdi,regs->rsi,regs->rdx,m);
    } else if(op==GU_DIR_ENTRY) {
        regs->rax=launch_dir_entry(sandbox,regs->rdi,regs->rsi,m);
    } else if(op==GU_DIR_OPEN) {
        regs->rax=launch_dir_open(sandbox,regs->rdi,m);
    } else if(op==GU_CAP_CLOSE) {
        regs->rax=launch_close(sandbox,regs->rdi);
    } else if(op==GU_CAP_WRITE) {
        regs->rax=launch_write(sandbox,regs->rdi,regs->rsi,regs->rdx,m);
#ifdef EIDOLON_MODEL_LINK
#ifdef EIDOLON_HOST_TOOLS
    } else if(op==GU_TOOL_SUBMIT || op==GU_TOOL_READ) {
        if(!health && sandbox->launch.active && (sandbox->launch.granted&GU_CAP_TOOL)) {
            regs->rax=op==GU_TOOL_SUBMIT?tool_submit(sandbox,thread,m,regs->rdi):
                tool_read(sandbox,thread,m,regs->rdi,regs->rsi,regs->rdx);
        } else {
            m->q.n=0;
            launch_denied(sandbox,"host-tool","tool");
        }
#endif
    } else if(op==GU_MODEL_COMPLETE || op==GU_MODEL_READ) {
        if(!health && model_permitted(sandbox)) {
            regs->rax=op==GU_MODEL_COMPLETE?model_complete(sandbox,thread,m):
                      model_read(sandbox,thread,m,regs->rdi,regs->rsi);
            if((model.owner!=sandbox || model.thread!=thread || model.state!=MODEL_WAITING) &&
               launch_expired(sandbox)) { fault(sandbox,"timeout"); return 0; }
        } else {
            m->q.n=0;
            launch_denied(sandbox,"model","model");
        }
#endif
#ifdef EIDOLON_RESTORE_POINTS
    } else if(op==GU_PUBLISH_DRAFT) {
        if(!health) regs->rax=publish_request(sandbox);
#endif
#ifdef EIDOLON_CONVERSATION
    } else if(op==GU_CONVERSATION_OPEN || op==GU_CONVERSATION_APPEND || op==GU_CONVERSATION_READ) {
        if(!health && sandbox->launch.active && (sandbox->launch.granted&GU_CAP_CONVERSATION)) {
            const uint64_t poll=op==GU_CONVERSATION_READ?regs->rdx:0;
            if(poll && (
#ifdef EIDOLON_AP_EXEC
                !resident || poll>GU_CONVERSATION_POLL_MS
#else
                1
#endif
            )) {
                m->q.n=0;
                regs->rax=GU_CONVERSATION_ERROR;
            } else {
                regs->rax=conversation_call(sandbox,op,regs->rdi,regs->rsi,m);
#ifdef EIDOLON_RESTORE_POINTS
                if(op==GU_CONVERSATION_OPEN && regs->rax && regs->rax!=GU_CONVERSATION_ERROR)
                    sandbox->launch.publish_conversation=regs->rax;
#endif
#ifdef EIDOLON_AP_EXEC
                if(!regs->rax && poll)
                    thread->conversation_poll_until=clk_monotonic_ns(&boot_clock)+poll*UINT64_C(1000000);
#endif
            }
        } else {
            m->q.n=0;
            regs->rax=GU_CONVERSATION_ERROR;
            launch_denied(sandbox,"conversation","conversation");
        }
#endif
#ifdef EIDOLON_BUILD_HANDOFF
    } else if(op==GU_HANDOFF_APPEND || op==GU_HANDOFF_SEAL) {
        if(sandbox->launch.handoff_mode==HANDOFF_BUILD)
            regs->rax=handoff_stage(op,regs->rdi,regs->rsi,regs->rdx,m);
#endif
    } else if(op==GU_SERVICE) {
        clear(&sandbox->reply,sizeof(sandbox->reply));
        if(sandbox->launch.active) {
            launch_denied(sandbox,"service","path");
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#else
    } else if(op==GU_SERVICE) {
        /* The sole worker is stopped and cannot change this mailbox
           during dispatch. No user pointer is dereferenced. */
        clear(&sandbox->reply,sizeof(sandbox->reply));
#endif
#ifdef EIDOLON_NATIVE_BROKER
        if(((m->q.op>=EI_JOURNAL_AVAILABLE && m->q.op<=EI_JOURNAL_CLOSE) ||
            (m->q.op>=EI_JOURNAL_FRESH && m->q.op<=EI_JOURNAL_SCOPE))
#ifdef EIDOLON_NATIVE_BROKER_FS
           && !sandbox->file_grant.restricted
#endif
        ) {
            if(health) sandbox->reply.rc=EJ_REFUSED;
            else native_journal(&m->q,&sandbox->reply);
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#ifndef EIDOLON_NATIVE_BROKER_FS
        /* No resident draft may coexist with broker publication/remount. */
        if(m->q.op==EI_BEGIN || m->q.op==EI_WRITE || m->q.op==EI_WRITE_AT ||
           m->q.op==EI_MKDIR || m->q.op==EI_SEAL || m->q.op==EI_DISCARD) {
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#endif
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        unsigned cut=0;
        const unsigned request=m->q.op;
        if((sandbox->file_grant.restricted!=0) != cap_request(request)) {
            sandbox->reply.rc=ES_DENIED;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
        const uint64_t before=efs_generation(&fs);
#if EIDOLON_NATIVE_BROKER_TEST
        if(request==EI_WRITE && fs_cut) { cut=fs_cut; fs_cut=0; }
        if(request==EI_CAP_READ && fs_cap_cut) { cut=fs_cap_cut; fs_cap_cut=0; }
        if(request==EI_PACKAGE_READ && fs_package_cut) { cut=fs_package_cut; fs_package_cut=0; }
#endif
        if(!b_service_fs_begin(request,cut)) {
            sandbox->reply.rc=ES_IO;
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
        if(before!=efs_generation(&fs)) {
            sandbox->package_source.view=0;
            /* Do not reuse an old ID for a new package in this VM. */
            sandbox->invalid_views=sandbox->nview;
        }
        if((health || sandbox->tx.value) && !fs.editing) {
            if(sandbox->tx.value) { (void)es_abort(&svc,sandbox->owner,sandbox->tx); sandbox->tx.value=0; sandbox->sealed=0; }
            sandbox->reply.rc=ES_STALE;
            (void)b_service_fs_end(request,0);
            bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
            return WORKER_RESUME;
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        if(m->q.op!=EI_PACKAGE_READ) sandbox->package_source.view=0;
        if(m->q.op==EI_PACKAGE_RESOLVE || m->q.op==EI_PACKAGE_READ) {
            if(health && sandbox->health_reads++>=512) {
#ifdef EIDOLON_NATIVE_BROKER_FS
                (void)b_service_fs_end(request,0);
#endif
                fault(sandbox,"health-read-limit"); return 0;
            }
            unsigned end=0;
            while(end<EI_PATH && m->q.path[end]) ++end;
            sandbox->reply.rc=ES_PATH;
            if(end<EI_PATH && m->q.op==EI_PACKAGE_RESOLVE && m->q.offset<=sandbox->nview &&
               (!m->q.offset || m->q.offset>sandbox->invalid_views)) {
                const pkg_ref *from=m->q.offset?&sandbox->package_views[m->q.offset-1]:0;
                pkg_ref next;
                sandbox->reply.rc=pkg_resolve(&fs,health!=0,from,m->q.path,&next);
                if(!sandbox->reply.rc) {
                    unsigned i=sandbox->invalid_views;
                    while(i<sandbox->nview && (!equals(sandbox->package_views[i].name,next.name) ||
                          !equals(sandbox->package_views[i].version,next.version))) ++i;
                    if(i==sandbox->nview) {
                        if(i==PK_VIEWS) sandbox->reply.rc=ES_LIMIT;
                        else { bytes(&sandbox->package_views[sandbox->nview],&next,sizeof(next)); ++sandbox->nview; }
                    } else {
                        for(unsigned j=0;j<32;j++) if(sandbox->package_views[i].hash[j]!=next.hash[j]) {
                            sandbox->reply.rc=ES_STALE; break;
                        }
                    }
                    if(!sandbox->reply.rc) sandbox->reply.value=i+1;
                }
            } else if(end<EI_PATH && m->q.op==EI_PACKAGE_READ && m->q.n<=EI_DATA) {
                unsigned id=m->q.bytes[0];
                if(id>sandbox->invalid_views && id<=sandbox->nview) package_slice(sandbox,health!=0,&sandbox->package_views[id-1],id,&m->q,end,&sandbox->reply);
            }
            if(sandbox->reply.rc) sandbox->package_source.view=0;
        } else if(m->q.op==EI_PACKAGE) {
            if(health && sandbox->health_reads++>=512) {
#ifdef EIDOLON_NATIVE_BROKER_FS
                (void)b_service_fs_end(request,0);
#endif
                fault(sandbox,"health-read-limit"); return 0;
            }
            unsigned end=0,slash=EI_PATH;
            while(end<EI_PATH && m->q.path[end]) {
                if(m->q.path[end]=='/' && slash==EI_PATH) slash=end;
                ++end;
            }
            char *module=0;
            if(slash<end) { m->q.path[slash]=0; module=m->q.path+slash+1; }
            size_t got=0;
            sandbox->reply.rc=end<EI_PATH && m->q.n<=EI_DATA?
                pkg_read(&fs,health!=0,m->q.path,module,m->q.offset,sandbox->reply.bytes,m->q.n,&got,&sandbox->reply.value):ES_PATH;
            sandbox->reply.n=(unsigned)got;
        } else if(health) sandbox->reply.rc=ES_DENIED;
        else
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
            if(sandbox->file_grant.restricted) dispatch_file_grant(sandbox,&m->q,&sandbox->reply);
            else
#endif
            eid_dispatch(&fs,&svc,sandbox->owner,"/work",&sandbox->tx,&sandbox->sealed,&m->q,&sandbox->reply);
#ifdef EIDOLON_NATIVE_BROKER_FS
        if(!sandbox->reply.rc && request==EI_BEGIN) clear(sandbox->draft_digest,sizeof(sandbox->draft_digest));
        if(sandbox->tx.value && m->q.n<=EI_DATA &&
           (request==EI_WRITE || request==EI_WRITE_AT || request==EI_MKDIR))
            nf_digest(sandbox->draft_digest,&m->q);
        (void)b_service_fs_end(request,cut);
        if(sandbox->tx.value && !fs.editing) {
            (void)es_abort(&svc,sandbox->owner,sandbox->tx); sandbox->tx.value=0; sandbox->sealed=0;
        }
#endif
        bytes(&m->a,&sandbox->reply,sizeof(sandbox->reply));
    } else if(op==GU_EXIT) {
#ifdef EIDOLON_GUEST_NATIVE
#ifdef EIDOLON_LAUNCH_RESIDENT
        if(sandbox->launch.active) {
            if(regs->rdi>255) { fault(sandbox,"exit-status"); return 0; }
            sandbox->launch.status=(unsigned)regs->rdi;
            sandbox->launch.reason=0;
            launch_seal_write(sandbox);
            done(sandbox);
            return 0;
        }
#endif
        if(regs->rdi) { fault(sandbox,"runtime-error"); return 0; }
        if(health) return sandbox->health_init!=0;
        done(sandbox);
#elif defined(EIDOLON_GUEST_LUAU)
        fault(sandbox,"wrong-exit-abi");
#else
        done(sandbox);
#endif
        return 0;
    } else { fault(sandbox,"bad-call"); return 0; }
    return WORKER_RESUME;
}
