#ifdef EIDOLON_NATIVE_BROKER_FS
#define NATIVE_CAP_HELP " | eid-cap PATH | eid-cap-rw PATH | eid-cap-dir PATH | eid-working-copy PATH | working-copy status / save ID[@LINEAGE] / publish ID[@LINEAGE] / drop | lineage | commit ID[@LINEAGE] | receipt ID[@LINEAGE]"
#else
#define NATIVE_CAP_HELP ""
#endif
#ifdef EIDOLON_LAUNCH_RESIDENT
#define NATIVE_RUN_HELP " | run [--grant LIST] [--time MS] [--memory BYTES] /work/PATH [ARG...] | launch receipts | limits show / set KEY VALUE ... / save"
#else
#define NATIVE_RUN_HELP ""
#endif
#ifdef EIDOLON_CONVERSATION
#define NATIVE_CONVERSATION_HELP " | conversation list / show ID / reply ID TEXT"
#else
#define NATIVE_CONVERSATION_HELP ""
#endif
#ifdef EIDOLON_AP_EXEC
#define NATIVE_JOB_HELP " | start --resident [--keep] ... | jobs | forget KEPT_ID / all | end LIVE_ID"
#else
#define NATIVE_JOB_HELP ""
#endif
#ifdef EIDOLON_RESTORE_POINTS
#define NATIVE_RESTORE_HELP " | history | undo GEN"
#else
#define NATIVE_RESTORE_HELP ""
#endif
#define NATIVE_HELP " | time | entropy | namespace enable | timestamps enable | identity PATH | stat PATH | ls [--ids] [PATH] | find NAME | elf check PATH" NATIVE_RUN_HELP " | log [N] | log save | log saved [N] | log autosave on / off | keyboard layout [uk / us] | interrupts | storage | memory | settings [reset / sandbox NAME] | set / unset [sandbox NAME] KEY [VALUE] | eid [PROFILE] | crash [enable / test]" NATIVE_CAP_HELP NATIVE_CONVERSATION_HELP NATIVE_JOB_HELP NATIVE_RESTORE_HELP
static void serial_dec(uint64_t v,unsigned width) {
    char b[21];
    unsigned n=0;
    do { b[n++]=(char)('0'+v%10); v/=10; } while(v || n<width);
    char one[2]={0,0};
    while(n) { one[0]=b[--n]; serial_write(one); }
}
static void serial_signed(int64_t v) {
    if(v<0) { serial_write("-"); serial_dec((uint64_t)0-(uint64_t)v,1); }
    else serial_dec((uint64_t)v,1);
}
/* ISO 8601 UTC. The wall clock only produces years 1 to 9999. */
static void serial_utc(int64_t t) {
    clk_civil c;
    clk_civil_from_unix(t,&c,0,0);
    serial_dec((uint64_t)c.year,4); serial_write("-"); serial_dec(c.month,2);
    serial_write("-"); serial_dec(c.day,2); serial_write("T"); serial_dec(c.hour,2);
    serial_write(":"); serial_dec(c.minute,2); serial_write(":"); serial_dec(c.second,2);
    serial_write("Z");
}
static void time_report(const char *prefix) {
    int64_t s;
    uint32_t ns;
    serial_write(prefix);
    if(clk_wall(&boot_clock,&s,&ns)) {
        serial_utc(s); serial_write(" unix="); serial_signed(s);
    } else serial_write("unavailable");
    serial_write(" monotonic_ns=");
    if(boot_clock.calibrated) serial_dec(clk_monotonic_ns(&boot_clock),1);
    else serial_write("unavailable");
    serial_write("\n");
}
static void entropy_report(const char *prefix) {
    serial_write(prefix); serial_write("source="); serial_write(ent_source_name(boot_entropy.source));
    serial_write(" status="); serial_write(ent_status_name(boot_entropy.status));
    serial_write(" samples="); serial_dec(boot_entropy.samples,1);
}
/* Sleep until any interrupt, or about 30 ms: HPET timer 0 when it is
   routed, else a local APIC one-shot. A tick that expires as the timer is
   stopped is taken here, in kernel mode, so it cannot end a program's next
   slice. A USB keyboard raises no interrupt; its controller queues key
   reports by itself (src/usb_keyboard.c), so 30 ms only bounds latency. */
static void timed_sleep_for(unsigned ns,unsigned apic_ticks) {
    if(hpet_ready) {
        hpet_arm(&hpet,ns);
        __asm__ volatile("sti; hlt; cli":::"memory");
        hpet_disarm(&hpet);
    } else {
        apic[0x320/4]=64;
        apic[0x380/4]=apic_ticks;
        __asm__ volatile("sti; hlt; cli":::"memory");
        apic[0x380/4]=0;
    }
    __asm__ volatile("sti; nop; cli":::"memory");
}
static void timed_sleep(void) {
    timed_sleep_for(30000000,2000000);
}
/* storage.interrupts applies once routing is known. */
#ifdef EIDOLON_AP_EXEC
static void background_idle(void) {
    /* AP completion IPIs wake this early; the timer also services polled
       input, pool-period rollover and AP watchdogs without busy polling. */
    apic[0x320/4]=64;
    apic[0x380/4]=30000;
    ++background_halts;
    __asm__ volatile("sti; hlt; cli":::"memory");
    apic[0x380/4]=0;
    __asm__ volatile("sti; nop; cli":::"memory");
}
#endif
static void storage_interrupts(unsigned on) {
    if(!irq_ready) return;
    nvme_idle=timed_sleep;
    (void)nvme_irq_set((int)on);
}
/* GU_KEY for a native program (see guest_abi.h). */
static uint64_t key_call(gu_sandbox *sandbox,uint64_t op,uint64_t arg,uint8_t *reply) {
    if(op==GU_KEY_LAYOUT) return console_layout()==KBD_UK;
    if(op==GU_KEY_CAPTURE) {
        const int ready=console_keyboard_ready();
        const int routed=sandbox_capture(sandbox,ready && arg);
        return (uint64_t)(ready && routed);
    }
    if(op!=GU_KEY_NEXT || arg>GU_KEY_WAIT_MAX || !sandbox->key_captured) return 0;
    const uint64_t wait_ns=arg*UINT64_C(1000000);
    const uint64_t start=boot_clock.calibrated?clk_monotonic_ns(&boot_clock):0;
    kbd_event e;
    for(;;) {
        if(console_event(&e)) break;
        if(!boot_clock.calibrated || clk_monotonic_ns(&boot_clock)-start>=wait_ns) return 0;
        if(input_expired()) return 0;
        console_flush();
        /* With IRQ1 routed a key wakes the HLT, and a short one-shot of the
           local APIC timer wakes it to notice the deadline; otherwise poll.
           Serial input does not end the wait. */
        if(irq_keyboard_routed || console_usb_keyboard()) timed_sleep();
        else __asm__ volatile("pause");
    }
    gu_key k;
    clear(&k,sizeof(k));
    k.key=e.key; k.down=e.down; k.mods=e.mods; k.text_len=e.text_len;
    bytes(k.text,e.text,sizeof(k.text));
    const char *name=kbd_key_name(e.key);
    for(unsigned i=0;name[i] && i<sizeof(k.name)-1;i++) k.name[i]=name[i];
    _Static_assert(sizeof(k)<=EI_DATA,"key reply fits the mailbox");
    bytes(reply,&k,sizeof(k));
    return 1;
}
/* MMIO that the firmware memory map does not describe as RAM. */
static int outside_ram(uint64_t base,uint64_t len) {
    const eidolon_handoff *h=eidolon_boot_handoff;
    const uint8_t *map=h->memory_map;
    for(size_t at=0;at+40<=h->map_bytes;at+=h->descriptor_bytes) {
        const uint8_t *row=map+at;
        uint32_t type; uint64_t start,pages;
        bytes(&type,row,4); bytes(&start,row+8,8); bytes(&pages,row+24,8);
        if(type==0 || type==11) continue; /* reserved or MMIO */
        if(pages>(UINT64_MAX-start)/4096) return 0;
        if(start<base+len && base<start+pages*4096) return 0;
    }
    return 1;
}
static settings gk_settings; /* defined with the settings code below */
/* F1, first step: route ISA IRQ1 (keyboard) and IRQ4 (COM1) through the
   I/O APIC that the MADT describes. Without a valid route, input stays
   polled exactly as before. */
static void irq_boot(void) {
    const eidolon_irq_routing *r=&eidolon_boot_handoff->irq;
    const console_status *c=console_state();
    const char *why=0;
    volatile uint32_t *io=0;
    unsigned entries=0;
    if(r->status<0) why="no-madt";
    else if(!r->status) why="malformed-madt";
    else if(r->lapic_base!=UINT32_C(0xfee00000)) why="local-apic-moved";
    else if(!r->ioapic_base || (r->ioapic_base&0x3ff) || !outside_ram(r->ioapic_base,0x20))
        why="ioapic-address";
    else {
        io=(volatile uint32_t *)(uintptr_t)r->ioapic_base;
        entries=ioapic_entries(io);
        if(entries<16 || ioapic_read(io,0)==UINT32_MAX) why="ioapic-unreadable";
    }
    const char *keyboard="none", *serial_reason="";
    if(!why) {
        /* Mask every pin first: this kernel polls everything else. */
        for(unsigned i=0;i<entries;i++) ioapic_write(io,(uint8_t)(0x10+2*i),IOAPIC_MASKED);
        const uint8_t self=(uint8_t)(apic[0x20/4]>>24);
        /* Only edge-triggered ISA routes: the kernel-mode wake only sends
           EOI, so a level-triggered line that stayed asserted until its
           device was drained would interrupt again at once, forever.
           Such a source stays polled. */
        const unsigned serial_level=!ioapic_isa_routable(r->isa_flags[4]);
        const uint64_t serial=serial_level?0:ioapic_entry(IRQ_SERIAL,r->isa_flags[4],self);
        if(serial_level) serial_reason=" (level-triggered)";
        if(serial && ioapic_route(io,r->ioapic_gsi_base,r->isa_gsi[4],serial)) {
            x86_out8(0x3f8+1,0x01);  /* IER: received data available */
            x86_out8(0x3f8+4,0x0b);  /* MCR: DTR, RTS and OUT2 (the IRQ gate) */
            irq_serial_routed=1;
        }
        if(c->keyboard==CK_READY) {
            keyboard="polled"; /* firmware left IRQ1 off; we do not reconfigure */
            const unsigned key_level=!ioapic_isa_routable(r->isa_flags[1]);
            if(key_level) keyboard="polled (level-triggered)";
            const uint64_t key=key_level?0:ioapic_entry(IRQ_KEYBOARD,r->isa_flags[1],self);
            if(c->keyboard_irq && key && ioapic_route(io,r->ioapic_gsi_base,r->isa_gsi[1],key)) {
                irq_keyboard_routed=1;
                keyboard="irq";
            }
        }
        irq_idle=irq_serial_routed && (c->keyboard!=CK_READY || irq_keyboard_routed);
        /* HPET: the counter must move, and keep moving through a 20 ms
           cross-check of the PIT-calibrated TSC bounded by 200 ms of TSC
           time, before timer 0 is routed; a stalled counter is reported
           and never used (timed sleeps keep the local APIC one-shot). */
        if(r->hpet_base && outside_ram(r->hpet_base,0x400) && hpet_init(&hpet,(uintptr_t)r->hpet_base)) {
            hpet_stalled=!hpet_advances();
            if(!hpet_stalled && boot_clock.calibrated) {
                const uint64_t ticks=hpet_ticks(hpet.period_fs,20000000);
                const uint64_t h0=hpet_counter(&hpet), t0=gk_tsc();
                while(!hpet_stalled && hpet_counter(&hpet)-h0<ticks) {
                    if(gk_tsc()-t0>boot_clock.hz/5) hpet_stalled=1;
                    __asm__ volatile("pause");
                }
                if(!hpet_stalled) {
                    const uint64_t dt=gk_tsc()-t0, dh=hpet_counter(&hpet)-h0;
                    const uint64_t ns=dh*hpet.period_fs/UINT64_C(1000000); /* about 2e7 */
                    const uint64_t hz=ns?dt*UINT64_C(1000000000)/ns:0;
                    hpet_ppm=hz && boot_clock.hz?((int64_t)hz-(int64_t)boot_clock.hz)*1000000/
                                                 (int64_t)boot_clock.hz:0;
                }
            }
            /* Q35 routes PCI INTx to GSIs 16–23; do not program one of
               those as an edge-triggered timer. Also keep the legacy
               timer, keyboard, cascade, serial and RTC inputs free. */
            uint32_t avoid=UINT32_C(0x00ff0000);
            static const unsigned legacy[]={0,1,2,4,8};
            for(unsigned i=0;i<sizeof(legacy)/sizeof(*legacy);i++) {
                const uint32_t gsi=r->isa_gsi[legacy[i]];
                avoid|=UINT32_C(1)<<legacy[i];
                if(gsi<32) avoid|=UINT32_C(1)<<gsi;
            }
            const unsigned route=hpet_stalled?32:hpet_pick_route(hpet.route_caps,avoid,
                                        r->ioapic_gsi_base,ioapic_entries(io));
            const uint64_t entry=ioapic_entry(IRQ_HPET,0,self);
            if(route<32 && route>=r->ioapic_gsi_base &&
               ioapic_route(io,r->ioapic_gsi_base,route,entry)) {
                hpet.route=route;
                hpet_ready=1;
            }
        }
        irq_ready=1;
    }
    KLOG_BEGIN(LOG_KERNEL,why?LOG_WARN:LOG_INFO);
    if(why) { serial_write("EIDOLON_INTERRUPTS polled reason="); serial_write(why); }
    else {
        serial_write("EIDOLON_INTERRUPTS ioapic="); serial_hex_width(r->ioapic_base,8);
        serial_write(" entries="); serial_dec(entries,1);
        serial_write(" keyboard="); serial_write(keyboard);
        if(irq_keyboard_routed) { serial_write(" gsi="); serial_dec(r->isa_gsi[1],1); }
        serial_write(irq_serial_routed?" serial=irq gsi=":" serial=polled");
        if(irq_serial_routed) serial_dec(r->isa_gsi[4],1);
        else serial_write(serial_reason);
        serial_write(irq_idle?" idle=hlt":" idle=poll");
    }
    serial_write("\n");
    KLOG_END();
    KLOG_BEGIN(LOG_CLOCK,LOG_INFO);
    if(!hpet.base) serial_write("EIDOLON_HPET none\n");
    else {
        serial_write("EIDOLON_HPET base="); serial_hex_width((uintptr_t)hpet.base,8);
        serial_write(" period_fs="); serial_dec(hpet.period_fs,1);
        serial_write(" timers="); serial_dec(hpet.timers,1);
        serial_write(hpet.wide?" counter=64":" counter=32");
        if(hpet_ready) { serial_write(" timer0=gsi"); serial_dec(hpet.route,1); }
        else serial_write(hpet_stalled?" timer0=unused counter=stalled":" timer0=unrouted");
        serial_write(" tsc_ppm="); serial_signed(hpet_ppm);
        serial_write("\n");
    }
    KLOG_END();
    storage_interrupts(setting_get(&gk_settings,SET_STORAGE_INTERRUPTS,SETTINGS_SYSTEM,0));
    nvme_stats n;
    KLOG_BEGIN(LOG_STORAGE,LOG_INFO);
    if(nvme_status(&n)) {
        serial_write("EIDOLON_STORAGE_INTERRUPTS ");
        serial_write(n.irq?"msix":n.msix?"polled (setting)":"polled (no msix)");
        serial_write(n.crash_queue?" crash_queue=2\n":" crash_queue=none\n");
    } else serial_write("EIDOLON_STORAGE_INTERRUPTS none\n");
    KLOG_END();
}
