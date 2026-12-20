static void background_list(void) {
    unsigned active_count=0;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id) {
        ++active_count;
        serial_write("EIDOLON_BG_JOB id="); serial_dec(background[i].id,1);
        const launch_state *l=&background[i].sandbox.launch;
        if(l->resident_ticks) {
            serial_write(" resident periods="); serial_dec(l->resident_periods,1);
            serial_write(" calls="); serial_dec(l->resident_calls,1);
            serial_write(" peak-ticks="); serial_dec(l->resident_peak,1);
            serial_write(" budget-ticks="); serial_dec(l->resident_ticks,1);
            serial_write(" age-ms="); serial_dec((clk_monotonic_ns(&boot_clock)-l->resident_since_ns)/1000000,1);
            serial_write(" backing-faults="); serial_dec(l->resident_faults,1);
        }
        serial_write("\n");
    }
    serial_write("EIDOLON_BG_JOBS live="); serial_dec(active_count,1);
    serial_write(" idle-halts="); serial_dec(background_halts,1); serial_write("\n");
    job_list();
}
static void revoke_file_lease(gu_sandbox *s,uint64_t serial) {
    for(unsigned i=0;i<s->launch.nfiles;i++) {
        if(s->launch.files[i].lease!=serial) continue;
        s->launch.files[i].handle=0;
        s->launch.files[i].lease=0;
        s->launch.files[i].origin=0;
        (void)efs_lease_close(&fs,serial);
    }
}
/* Close every file in one sandbox that was opened through a directory. */
static void revoke_file_origin(gu_sandbox *s,uint64_t origin) {
    for(unsigned i=0;i<s->launch.nfiles;i++) {
        if(s->launch.files[i].origin!=origin || !s->launch.files[i].lease) continue;
        const uint64_t serial=s->launch.files[i].lease;
        s->launch.files[i].handle=s->launch.files[i].lease=s->launch.files[i].origin=0;
        (void)efs_lease_close(&fs,serial);
    }
}
static void background_revoke(const char *arg) {
    uint64_t id=0,handle=0;
    if(!pool_value(&arg,&id) || !pool_value(&arg,&handle) || *arg || !id || !handle) goto refuse;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
        if(background[i].kept_id) {
            serial_write("EIDOLON_BG_REFUSED forget-before-revoke\n");
            return;
        }
        gu_sandbox *root=&background[i].sandbox;
        /* A file handle revokes that file; the directory handle revokes the
           directory and every file opened through it. Each file is revoked
           wherever it was passed on in the tree. */
        const int directory=handle==root->launch.dir.handle;
        const uint64_t serial=directory?0:process_file(&root->launch,handle);
        if(!directory && !serial) goto refuse;
        worker_ap_quiesce(root,0);
        for(unsigned j=0;j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=root) continue;
            worker_ap_quiesce(&c->sandbox,0);
        }
        for(unsigned j=0;j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=root) continue;
            if(directory) revoke_file_origin(&c->sandbox,handle);
            else revoke_file_lease(&c->sandbox,serial);
        }
        if(directory) {
            revoke_file_origin(root,handle);
            clear(&root->launch.dir,sizeof(root->launch.dir));
        } else revoke_file_lease(root,serial);
        serial_write("EIDOLON_BG_GRANT_REVOKED\n");
        return;
    }
refuse:
    serial_write("EIDOLON_BG_REFUSED unknown-job-or-grant\n");
}
static gu_thread *input_waiter(gu_sandbox *s,gu_thread *primary,int key) {
    if(primary->input_op && ((primary->input_op==GU_KEY)==key)) return primary;
    for(unsigned i=1;i<=GU_EXTRA_THREADS;i++) {
        process_thread *t=process_find_thread(s,i);
        if(t && t->thread.input_op && ((t->thread.input_op==GU_KEY)==key)) return &t->thread;
    }
    return 0;
}
static void background_input(const char *arg,int key) {
    uint64_t id=0,code=0;
    const char *separator=arg;
    while(*separator && *separator!=' ') ++separator;
    if(!launch_decimal(arg,(unsigned)(separator-arg),&id) || !id) goto refuse;
    arg=*separator?separator+1:separator;
    if(key && (!pool_value(&arg,&code) || !code || code>UINT16_MAX ||
               (arg[0] && (arg[1] || (unsigned char)arg[0]<32 || (unsigned char)arg[0]>=127))))
        goto refuse;
    for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
        detached_root *root=&background[i];
        gu_sandbox *owner=&root->sandbox;
        gu_thread *t=input_waiter(owner,&root->thread,key);
        for(unsigned j=0;!t && j<PROCESS_CHILDREN;j++) {
            process_child *c=&process_children[j];
            if(c->state!=CHILD_LIVE || c->sandbox.launch.root!=&root->sandbox) continue;
            t=input_waiter(&c->sandbox,&c->thread,key);
            if(t) owner=&c->sandbox;
        }
        if(!(owner->launch.granted&GU_CAP_INPUT) || owner->launch.stranded) goto refuse;
        if(key) {
            if(!owner->launch.virtual_capture) goto refuse;
            gu_key evt={.key=(uint16_t)code,.down=1,.text_len=arg[0]!=0,
                         .text={(uint8_t)arg[0]},.name="console"};
            if(t) {
                bytes(t->mail_snapshot->q.bytes,&evt,sizeof(evt));
                t->regs.rax=1;
                REPLAY_DEFERRED(t,REPLAY_KEY);
            } else {
                if(owner->launch.queued_key) goto refuse;
                owner->launch.virtual_key=evt;
                owner->launch.queued_key=1;
            }
        } else {
            if(!t) goto refuse;
            const size_t limit=t->input_op==GU_PASTE_LINE?EI_DATA:GU_LINE_BYTES;
            size_t n=0;
            while(arg[n] && n<limit) ++n;
            if(n>=limit) goto refuse;
            if(t->input_op==GU_PASTE_LINE)
                for(size_t j=0;j<n;j++) if(unsupported_byte((uint8_t)arg[j])) goto refuse;
            bytes(t->mail_snapshot->q.bytes,arg,n+1);
            t->regs.rax=n;
            REPLAY_DEFERRED(t,REPLAY_LINE);
        }
        if(t) t->input_op=0;
        serial_write("EIDOLON_JOB_INPUT accepted\n");
        return;
    }
refuse:
    serial_write("EIDOLON_JOB_INPUT refused\n");
}
static void background_end(const char *arg) {
    unsigned len=0;
    while(arg[len]) ++len;
    uint64_t id=0;
    if(launch_decimal(arg,len,&id) && id)
        for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==id) {
            detached_root *root=&background[i];
            root->sandbox.launch.reason="ended-by-console";
            process_end_root(&root->sandbox);
            sandbox_discard(&root->sandbox);
            background_finish(root);
            return;
        }
    serial_write("EIDOLON_BG_REFUSED unknown-job\n");
}
