static void storage_command(void) {
    nvme_stats n;
    if(!nvme_status(&n)) { serial_write("storage nvme=none\n"); return; }
    serial_write("storage completions="); serial_write(n.irq?"msix":"polled");
    serial_write(n.msix?" msix=yes":" msix=no");
    serial_write(" irq_completions="); serial_dec(n.irq_completions,1);
    serial_write(" polled_completions="); serial_dec(n.polled_completions,1);
    serial_write(" irq_waits="); serial_dec(n.irq_waits,1);
    serial_write(" nvme_wakes="); serial_dec(gu_irq_counts[3],1);
    serial_write(" nvme_interrupts="); serial_dec(gu_irq_counts[3]+irq_exits[3],1);
    serial_write(n.crash_queue?" crash_queue=2\n":" crash_queue=none\n");
}
static void interrupts_command(void) {
    serial_write("interrupts keyboard=");
    serial_write(irq_keyboard_routed?"irq":console_state()->keyboard==CK_READY?"polled":"none");
    serial_write(irq_serial_routed?" serial=irq":" serial=polled");
    serial_write(irq_idle?" idle=hlt":" idle=poll");
    serial_write(" wake_keyboard="); serial_dec(gu_irq_counts[1],1);
    serial_write(" wake_serial="); serial_dec(gu_irq_counts[2],1);
    serial_write(" exit_keyboard="); serial_dec(irq_exits[1],1);
    serial_write(" exit_serial="); serial_dec(irq_exits[2],1);
    serial_write(" wake_nvme="); serial_dec(gu_irq_counts[3],1);
    serial_write(" wake_hpet="); serial_dec(gu_irq_counts[4],1);
    serial_write(hpet_ready?" hpet=routed":" hpet=none");
    serial_write("\n");
}
static void console_boot(void) {
    console_init(eidolon_boot_handoff);
    const unsigned usb=console_usb_init(outside_ram);
    const console_status *c=console_state();
    /* Lines printed before the screen existed are already in the log. */
    for(uint64_t seq=log_first(&klog);seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        for(unsigned i=0;e && i<e->len;i++) console_feed((uint8_t)e->text[i]);
        console_feed('\r'); console_feed('\n');
    }
    KLOG_BEGIN(LOG_DISPLAY,c->display==CD_REFUSED?LOG_WARN:LOG_INFO);
    serial_write("EIDOLON_DISPLAY ");
    if(c->display==CD_READY) {
        serial_write("console cols="); serial_dec(c->cols,1);
        serial_write(" rows="); serial_dec(c->rows,1);
        serial_write(" mode="); serial_dec(c->width,1); serial_write("x"); serial_dec(c->height,1);
        serial_write(c->cache==FB_WC?" cache=wc":c->cache==FB_UC_MINUS?" cache=uc-":" cache=uc");
    } else if(c->display==CD_REFUSED) {
        serial_write("refused mode="); serial_dec(c->width,1); serial_write("x"); serial_dec(c->height,1);
    } else serial_write("none");
    serial_write("\n");
    KLOG_END();
    KLOG_BEGIN(LOG_KEYBOARD,c->keyboard==CK_REFUSED?LOG_WARN:LOG_INFO);
    serial_write("EIDOLON_KEYBOARD ");
    serial_write(c->keyboard==CK_READY?"ps2 ready layout=":c->keyboard==CK_REFUSED?"ps2 refused":
                 c->keyboard==CK_NOT_ADVERTISED?"ps2 not-advertised":"ps2 not-probed");
    if(c->keyboard==CK_READY) serial_write(kbd_layout_name(console_layout()));
    serial_write("\n");
    KLOG_END();
    if(usb!=USB_KEY_NONE) {
        KLOG_BEGIN(LOG_KEYBOARD,usb==USB_KEY_READY?LOG_INFO:LOG_WARN);
        serial_write(usb==USB_KEY_READY?"EIDOLON_USB_KEYBOARD ready transport=poll\n":
                     usb==USB_KEY_QUARANTINED?"EIDOLON_USB_KEYBOARD quarantined\n":"EIDOLON_USB_KEYBOARD refused\n");
        KLOG_END();
    }
}
static void native_time_boot(void) {
    clk_init(&boot_clock,eidolon_rtc_century);
    log_init(&klog,gk_mono,gk_wall_ns,&boot_clock);
    log_set_sink(&klog,gk_sink,0);
    serial_capture=gk_capture;
    serial_mirror=gk_mirror;
    KLOG_BEGIN(LOG_CLOCK,boot_clock.calibrated?LOG_INFO:LOG_WARN);
    serial_write("EIDOLON_CLOCK tsc_hz=");
    if(boot_clock.calibrated) serial_dec(boot_clock.hz,1);
    else serial_write("unavailable");
    serial_write(" invariant_tsc="); serial_write(boot_clock.invariant?"1":"0");
    serial_write(" century=");
    serial_write(boot_clock.century==CLK_CENTURY_RTC?"rtc":"assumed");
    serial_write(" century_register=");
    if(boot_clock.century_register) { serial_write("0x"); serial_hex_width(boot_clock.century_register,2); }
    else serial_write(eidolon_rtc_century<0?"no-fadt":"none");
    time_report(" wall=");
    KLOG_END();
    (void)ent_detect(&boot_entropy);
    KLOG_BEGIN(LOG_ENTROPY,boot_entropy.status==ENT_OK?LOG_INFO:LOG_WARN);
    entropy_report("EIDOLON_ENTROPY ");
    serial_write("\n");
    KLOG_END();
    /* A boot identifier ties persisted log lines to one boot. */
    uint8_t id[8];
    if(ent_fill(&boot_entropy,id,sizeof(id))==ENT_OK)
        for(unsigned i=0;i<sizeof(id);i++) klog_boot=klog_boot<<8|id[i];
    else klog_boot=gk_tsc()^((uint64_t)gk_wall_ns(&boot_clock)<<1);
    KLOG_BEGIN(LOG_LOG,LOG_INFO);
    serial_write("EIDOLON_LOG ring entries="); serial_dec(LOG_ENTRIES,1);
    serial_write(" boot="); serial_hex_width(klog_boot,16); serial_write("\n");
    KLOG_END();
    console_boot();
}
static void entropy_command(void) {
    uint8_t sample[16];
    entropy_report("entropy ");
    if(ent_fill(&boot_entropy,sample,sizeof(sample))==ENT_OK) {
        serial_write(" sample=");
        for(unsigned i=0;i<sizeof(sample);i++) serial_hex_width(sample[i],2);
    } else {
        serial_write(" sample=refused reason="); serial_write(ent_status_name(boot_entropy.status==ENT_OK?ENT_UNAVAILABLE:boot_entropy.status));
    }
    serial_write("\n");
}
