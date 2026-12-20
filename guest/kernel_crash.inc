/* Crash dumps (plan section 13, milestone 3) in the EidolonFS crash area:
   block 0 is a header, the text follows. The fault path writes them with
   the storage device directly, never through the filesystem, and the next
   boot imports them into /system/crash/BOOT and clears the header. */
enum { CRASH_TEXT=(EFS_CRASH_BLOCKS-1)*EFS_BLOCK };
static _Alignas(EFS_BLOCK) uint8_t crash_head[EFS_BLOCK], crash_text[CRASH_TEXT];
static size_t crash_used;
static uint64_t crash_base;
static efs_device crash_dev;
static unsigned crash_ready, crash_holding, crash_queue;
static const char *maintenance_fenced(void);
static void crash_put(const char *t,size_t n) {
    for(size_t i=0;i<n && crash_used<CRASH_TEXT;i++) crash_text[crash_used++]=(uint8_t)t[i];
}
static void crash_str(const char *t) { size_t n=0; while(t[n]) ++n; crash_put(t,n); }
static void crash_hex(const char *label,uint64_t v) {
    static const char digits[]="0123456789abcdef";
    char b[16];
    for(unsigned i=0;i<16;i++) b[i]=digits[(v>>(60-4*i))&15];
    crash_str(label); crash_put(b,16);
}
static void crash_le(uint8_t *p,uint64_t v,unsigned n) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(8*i));
}
static uint64_t crash_get(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
/* Who owns which frames, for `memory` and optional post-save output. */
#ifdef EIDOLON_FRAME_SEED
static const char *owner_label(uint64_t owner) {
    if(owner==FRAME_SEED_RECOVERY_OWNER) return "recovery";
    if(owner==FRAME_SEED_NVME_OWNER) return "nvme";
    if(owner==FRAME_SEED_RECORD_PARENT) return "recordings";
    if(owner>=FRAME_SEED_BROKER_BASE) return "broker";
    if(owner>=(UINT64_C(1)<<62)) return "dynamic";
    return "account";
}
#endif
static void memory_summary(void (*out)(const char *),void (*hex)(const char *,uint64_t),
                           void (*dec)(const char *,uint64_t)) {
#ifdef EIDOLON_FRAME_SEED
    static fp_owner_row rows[16];
    fp_summary sum;
    if(!frame_seed_summary(&sum,rows,16)) { out("frames inconsistent\n"); return; }
    dec("frames total=",sum.frames); dec(" runs=",sum.runs); dec(" free=",sum.fresh+sum.zero);
    dec(" owned=",sum.owned); dec(" quarantined=",sum.quarantined); dec(" dirty=",sum.dirty);
    dec(" dma=",sum.dma); dec(" loaned=",sum.loaned); dec(" owners=",sum.owners);
    out("\n");
    const unsigned shown=sum.owners-sum.more;
    for(unsigned i=0;i<shown;i++) {
        hex("owner ",rows[i].owner); out(" "); out(owner_label(rows[i].owner));
        dec(" owned=",rows[i].owned); dec(" quarantined=",rows[i].quarantined);
        dec(" dirty=",rows[i].dirty); dec(" dma=",rows[i].dma); dec(" loaned=",rows[i].loaned);
        out("\n");
    }
    if(sum.more) { dec("owners not shown=",sum.more); out("\n"); }
#else
    (void)hex; (void)dec;
    out("frames none (no frame pool in this image)\n");
#endif
}
static void mem_out(const char *t) { serial_write(t); }
static void mem_hex(const char *l,uint64_t v) { serial_write(l); serial_hex_width(v,16); }
static void mem_dec(const char *l,uint64_t v) { serial_write(l); serial_dec(v,1); }
static void memory_command(void) { memory_summary(mem_out,mem_hex,mem_dec); }
_Noreturn void gu_crash(const struct frame *t) {
    static unsigned entered;
    /* The fault may have happened inside the framebuffer mapping or
       log sink. Never reenter either one on the fatal path. */
    serial_capture=0;
    serial_mirror=0;
    if(entered++) {
        x86_out8(0xcf9,6);
        for(;;) __asm__ volatile("cli; hlt");
    }
    uint64_t cr2,cr3;
    __asm__ volatile("mov %%cr2,%0; mov %%cr3,%1":"=r"(cr2),"=r"(cr3));
    crash_used=0;
    crash_str("EIDOLON_CRASH");
    crash_hex(" boot=",klog_boot); crash_hex(" vector=",t->vec); crash_hex(" error=",t->error);
    crash_hex(" rip=",t->rip); crash_hex(" cs=",t->cs); crash_hex(" rflags=",t->flags);
    crash_hex(" rsp=",t->rsp); crash_hex(" ss=",t->ss); crash_hex(" cr2=",cr2); crash_hex(" cr3=",cr3);
    crash_str("\nregisters");
    const uint64_t r[15]={t->rax,t->rbx,t->rcx,t->rdx,t->rbp,t->rsi,t->rdi,t->r8,t->r9,t->r10,
                          t->r11,t->r12,t->r13,t->r14,t->r15};
    static const char *const names[15]={" rax="," rbx="," rcx="," rdx="," rbp="," rsi="," rdi=",
        " r8="," r9="," r10="," r11="," r12="," r13="," r14="," r15="};
    for(unsigned i=0;i<15;i++) crash_hex(names[i],r[i]);
    /* The saved RSP is evidence, not proof that its memory is mapped. */
    crash_hex("\nstack rsp=",t->rsp);
    crash_str("\nlog\n");
    char line[LOG_TEXT+256];
    uint64_t seq=klog.next>32?klog.next-32:1;
    if(seq<log_first(&klog)) seq=log_first(&klog);
    for(;seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        const size_t n=e && e->len<=LOG_TEXT?log_format(e,klog_boot,line,sizeof(line)):0;
        crash_put(line,n);
    }
    crash_str("end\n");
    const char *why=crash_holding?"holding-previous-dump":!crash_ready?"no-crash-area":!crash_dev.write || !crash_dev.flush?"read-only":0;
    if(!why) {
        nvme_crash_fatal();
        clear(crash_head,sizeof(crash_head));
        bytes(crash_head,"EIDCRSH1",8);
        crash_le(crash_head+8,klog_boot,8); crash_le(crash_head+16,crash_used,8);
        crash_le(crash_head+24,gk_wall_ns(&boot_clock),8);
        crash_le(crash_head+32,efs_crc(crash_text,crash_used),4);
        crash_le(crash_head+4092,efs_crc(crash_head,4092),4);
        /* Text first, header last: a torn dump has no valid header. */
        for(uint64_t b=0;!why && b*EFS_BLOCK<crash_used;b++)
            if(!crash_dev.write(crash_dev.ctx,crash_base+1+b,crash_text+b*EFS_BLOCK)) why="write";
        if(!why && !crash_dev.flush(crash_dev.ctx)) why="flush";
        if(!why && !crash_dev.write(crash_dev.ctx,crash_base,crash_head)) why="write";
        if(!why && !crash_dev.flush(crash_dev.ctx)) why="flush";
    }
    /* Publish before touching slow or unavailable output devices. */
    serial_write("\n");
    serial_emit((const char *)crash_text,crash_used);
    if(why) { serial_write("EIDOLON_CRASH_NOT_SAVED reason="); serial_write(why); }
    else {
        serial_write("EIDOLON_CRASH_SAVED bytes="); serial_dec(crash_used,1);
        nvme_stats n;
        if(crash_queue && nvme_status(&n)) { serial_write(" controller_resets="); serial_dec(n.crash_resets,1); }
    }
    /* The save attempt has finished. Frame ownership is supplementary
       serial output, never a dependency of the on-disk report. */
    serial_write("\n");
    memory_command();
    serial_write("EIDOLON_CRASH rebooting\n");
    x86_out8(0xcf9,6);
    for(;;) __asm__ volatile("cli; hlt");
}
/* At boot: find the area, import a saved dump, then clear it. */
static void crash_boot(void) {
    uint64_t base=0,blocks=0;
    char path[32]="/system/crash/";
    if(efs_crash_area(&fs,&base,&blocks)) {
        KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
        serial_write("EIDOLON_CRASH area=none\n");
        KLOG_END();
        return;
    }
    crash_base=base; crash_dev=fs.dev;
    /* Prefer the dedicated queue pair: a fault inside the filesystem's own
       NVMe command cannot leave it half-used. */
    crash_queue=fs.dev.write && nvme_crash_device(&fs.dev,&crash_dev);
    crash_ready=crash_dev.write && crash_dev.flush;
    /* Gather the facts, then let the tested policy decide; only an
       imported or provably corrupt dump is ever erased. */
    crash_facts facts={0};
    uint64_t boot=0,size=0;
    facts.header_read=fs.dev.read(fs.dev.ctx,base,crash_head);
    if(facts.header_read) {
        facts.header_blank=!crash_get(crash_head,8) && !crash_get(crash_head+16,8);
        boot=crash_get(crash_head+8,8); size=crash_get(crash_head+16,8);
        facts.header_valid=crash_get(crash_head,8)==crash_get((const uint8_t *)"EIDCRSH1",8) &&
                           crash_get(crash_head+4092,4)==efs_crc(crash_head,4092) &&
                           size<=CRASH_TEXT;
    }
    if(facts.header_read && !facts.header_blank && facts.header_valid) {
        facts.payload_read=1;
        for(uint64_t b=0;facts.payload_read && b*EFS_BLOCK<size;b++)
            facts.payload_read=fs.dev.read(fs.dev.ctx,base+1+b,crash_text+b*EFS_BLOCK);
        facts.payload_valid=facts.payload_read &&
                            crash_get(crash_head+32,4)==efs_crc(crash_text,(size_t)size);
    }
    efs_rc rc=EFS_STATE;
    const char *why=0;
    if(facts.payload_valid) {
        static const char digits[]="0123456789abcdef";
        for(unsigned i=0;i<16;i++) path[14+i]=digits[(boot>>(60-4*i))&15];
        path[30]=0;
        if((why=maintenance_fenced())) {}
        else if((rc=efs_begin(&fs,"/"))) why="draft-unavailable";
        else {
            rc=efs_create(&fs,"/system",EFS_DIR);
            if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,"/system/crash",EFS_DIR);
            if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,path,EFS_FILE);
            if(!rc || rc==EFS_EXISTS) rc=efs_replace(&fs,path,crash_text,(size_t)size);
            if(!rc) rc=efs_commit(&fs,0,0);
            if(fs.editing) efs_discard(&fs);
            if(rc) why="not-published";
        }
        facts.imported=!why;
    }
    const enum crash_state state=crash_assess(&facts);
    const char *cleared="";
    if(crash_clear(state)) {
        /* Through the filesystem's own device: the crash device may reset
           the controller, which only the fatal path may do. */
        if(!fs.dev.write || !fs.dev.flush) cleared=" clear=read-only";
        else {
            clear(crash_head,sizeof(crash_head));
            cleared=fs.dev.write(fs.dev.ctx,base,crash_head) && fs.dev.flush(fs.dev.ctx)?
                    "":" clear=failed";
        }
    }
    if(state!=CRASH_EMPTY) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_CRASH_FOUND state="); serial_write(crash_state_name(state));
        if(facts.payload_valid) {
            serial_write(" boot="); serial_hex_width(boot,16);
            serial_write(" bytes="); serial_dec(size,1);
        }
        if(state==CRASH_IMPORTED) { serial_write(" path="); serial_write(path); }
        if(why) {
            serial_write(" reason="); serial_write(why);
            serial_write(" rc="); serial_hex_width((unsigned)rc,2);
            serial_write(" kept=yes");
        }
        serial_write(cleared);
        serial_write("\n");
        KLOG_END();
    }
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_CRASH area="); serial_dec(base,1);
    serial_write(" blocks="); serial_dec(blocks,1);
    /* A dump kept for the next boot is not overwritten by a new fault. */
    if(state==CRASH_IMPORT_REFUSED || state==CRASH_UNREADABLE) {
        crash_ready=0; crash_holding=1;
        serial_write(" state=holding-dump");
    } else serial_write(crash_ready?" state=ready":" state=read-only");
    serial_write(crash_queue?" path=nvme-queue2\n":" path=shared\n");
    KLOG_END();
}
static void crash_command(const char *cmd) {
    if(equals(cmd,"crash test")) {
        serial_write("crash test: faulting in the kernel\n");
        __asm__ volatile("ud2");
    }
    if(equals(cmd,"crash test nvme") || equals(cmd,"crash test nvme-reset")) {
        /* Fault inside the NVMe driver with a filesystem command in
           flight; nvme-reset also disables the controller first. */
        if(!nvme_fault_arm(&fs.dev,equals(cmd,"crash test nvme")?1:2)) {
            serial_write("crash test refused: writable NVMe required\n");
            return;
        }
        serial_write("crash test: faulting inside the NVMe driver\n");
        (void)fs.dev.flush(fs.dev.ctx);
        (void)nvme_fault_arm(&fs.dev,0);
        serial_write("crash test: the armed fault did not fire\n");
        return;
    }
    if(equals(cmd,"crash enable")) {
        efs_rc rc=EFS_OK;
        const char *why=maintenance_fenced();
        if(!why && (rc=efs_begin(&fs,"/"))) why="draft-unavailable";
        if(!why) {
            rc=efs_crash_enable(&fs);
            if(!rc) rc=efs_commit(&fs,0,0);
            if(fs.editing) efs_discard(&fs);
            if(rc) why=rc==EFS_LIMIT?"area-in-use":"not-published";
        }
        KLOG_BEGIN(LOG_STORAGE,why?LOG_WARN:LOG_INFO);
        if(why) {
            serial_write("EIDOLON_CRASH_AREA_REFUSED "); serial_write(why);
            serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        } else {
            serial_write("EIDOLON_CRASH_AREA_ENABLED generation=");
            serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        }
        KLOG_END();
        if(!why) crash_boot();
        return;
    }
    uint64_t base,blocks;
    if(efs_crash_area(&fs,&base,&blocks)) { serial_write("crash area=none (crash enable)\n"); return; }
    serial_write("crash area="); serial_dec(base,1); serial_write(" blocks="); serial_dec(blocks,1);
    serial_write(crash_ready?" state=ready":" state=read-only");
    serial_write(crash_queue?" path=nvme-queue2\n":" path=shared\n");
}
