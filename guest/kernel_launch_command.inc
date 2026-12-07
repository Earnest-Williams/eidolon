static void run_command(const char *cmd,int detach) {
    gu_sandbox *s=&worker_sandbox;
#ifdef EIDOLON_AP_EXEC
    detached_root *root=0;
#else
    (void)detach;
#endif
    char path[GU_ARG_BYTES_MAX+1];
    char argument[GU_ARG_COUNT_MAX][GU_ARG_BYTES_MAX+1];
    const char *argv[GU_ARG_COUNT_MAX];
    char file_path[GU_LAUNCH_FILES_MAX][GU_ARG_BYTES_MAX+1];
    char dir_path[GU_ARG_BYTES_MAX+1], write_path[GU_ARG_BYTES_MAX+1];
    unsigned argc=0, nfiles=0, ndirs=0, nwrites=0;
    uint64_t time_ms=GU_LAUNCH_TIME_DEFAULT_MS, memory=GU_LAUNCH_MEMORY_DEFAULT;
    uint64_t granted=GU_CAP_CONSOLE;
#ifdef EIDOLON_MODEL_LINK
    /* The system setting, unless this launch names its own. */
    uint64_t model_wait=setting_get(&gk_settings,SET_MODEL_WAIT_SECONDS,SETTINGS_SYSTEM,0);
#endif
    const char *p=cmd;
    int have_path=0;
#ifdef EIDOLON_AP_EXEC
    unsigned ap_slot=0,child_ap=0,pool=0;
    unsigned resident=0,time_given=0,cpu_ms=0;
#endif
    for(;;) {
        while(*p==' ') ++p;
        if(!*p) break;
        const char *at=p;
        while(*at && *at!=' ') ++at;
        const unsigned n=(unsigned)(at-p);
        if(!have_path && n>2 && p[0]=='-' && p[1]=='-') {
#ifdef EIDOLON_AP_EXEC
            if(launch_is(p,n,"--resident")) {
                resident=1;
                p=at;
                continue;
            }
#endif
            const char *value=p+n;
            while(*value==' ') ++value;
            const char *end=value;
            while(*end && *end!=' ') ++end;
            const unsigned vn=(unsigned)(end-value);
            if(launch_is(p,n,"--grant")) {
                unsigned start=0;
                for(unsigned i=0;i<=vn;i++) {
                    if(i<vn && value[i]!=',') continue;
                    const unsigned len=i-start;
                    const char *item=value+start;
                    start=i+1;
                    if(!len) { launch_refused("capability-not-granted"); return; }
                    if(launch_is(item,len,"console")) granted|=GU_CAP_CONSOLE;
                    else if(launch_is(item,len,"input")) granted|=GU_CAP_INPUT;
                    else if(launch_is(item,len,"clock")) granted|=GU_CAP_CLOCK;
                    else if(launch_is(item,len,"random")) granted|=GU_CAP_RANDOM;
                    else if(launch_is(item,len,"spawn")) granted|=GU_CAP_SPAWN;
                    else if(launch_is(item,len,"threads")) granted|=GU_CAP_THREADS;
#ifdef EIDOLON_MODEL_LINK
                    else if(launch_is(item,len,"model")) granted|=GU_CAP_MODEL;
#endif
#ifdef EIDOLON_CONVERSATION
                    else if(launch_is(item,len,"conversation")) granted|=GU_CAP_CONVERSATION;
#endif
                    else if(len>5 && launch_is(item,5,"file:")) {
                        const unsigned fn=len-5;
                        if(!fn || fn>GU_ARG_BYTES_MAX || nfiles==GU_LAUNCH_FILES_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<fn;j++) file_path[nfiles][j]=item[5+j];
                        file_path[nfiles][fn]=0;
                        ++nfiles;
                    } else if(len>4 && launch_is(item,4,"dir:")) {
                        const unsigned dn=len-4;
                        if(dn>GU_ARG_BYTES_MAX || ndirs==GU_LAUNCH_DIRS_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<dn;j++) dir_path[j]=item[4+j];
                        dir_path[dn]=0;
                        ++ndirs;
                    } else if(len>6 && launch_is(item,6,"write:")) {
                        const unsigned wn=len-6;
                        if(wn>GU_ARG_BYTES_MAX || nwrites==GU_LAUNCH_WRITES_MAX) {
                            launch_refused("capability-not-granted"); return;
                        }
                        for(unsigned j=0;j<wn;j++) write_path[j]=item[6+j];
                        write_path[wn]=0;
                        ++nwrites;
                    } else { launch_refused("capability-not-granted"); return; }
                }
                if(!vn) { launch_refused("capability-not-granted"); return; }
#ifdef EIDOLON_AP_EXEC
            } else if(launch_is(p,n,"--cpu-ms")) {
                uint64_t parsed=0;
                if(!launch_decimal(value,vn,&parsed) || !parsed || parsed>GU_RESIDENT_CPU_MAX_MS) {
                    launch_refused("invalid-resident-budget"); return;
                }
                cpu_ms=(unsigned)parsed;
            } else if(launch_is(p,n,"--pool")) {
                uint64_t parsed=0;
                if(!launch_decimal(value,vn,&parsed) || !parsed || parsed>=CP_POOLS ||
                   !core_pools.pools[parsed].kind) { launch_refused("core-pool-unavailable"); return; }
                pool=(unsigned)parsed;
            } else if(launch_is(p,n,"--ap") || launch_is(p,n,"--child-ap")) {
                uint64_t parsed=0;
                if(!launch_decimal(value,vn,&parsed) || !parsed || parsed>ap_resident_count() || !(core_pools.usable&(1u<<(unsigned)parsed))) {
                    launch_refused("application-processor-unavailable"); return;
                }
                if(launch_is(p,n,"--ap")) ap_slot=(unsigned)parsed;
                else child_ap=(unsigned)parsed;
#endif
#ifdef EIDOLON_MODEL_LINK
            } else if(launch_is(p,n,"--model-wait")) {
                if(!launch_decimal(value,vn,&model_wait) || !model_wait) { launch_refused("invalid-option"); return; }
                if(model_wait>GU_MODEL_WAIT_MAX_SECONDS) { launch_refused("over-budget"); return; }
#endif
            } else if(launch_is(p,n,"--time") || launch_is(p,n,"--memory")) {
                uint64_t parsed=0;
                const uint64_t limit=launch_is(p,n,"--time")?GU_LAUNCH_TIME_MAX_MS:
                                                              GU_LAUNCH_MEMORY_MAX;
                if(!launch_decimal(value,vn,&parsed)) { launch_refused("invalid-option"); return; }
                if(launch_is(p,n,"--time") && !parsed) { launch_refused("invalid-option"); return; }
                if(parsed>limit) { launch_refused("over-budget"); return; }
                if(launch_is(p,n,"--time")) {
                    time_ms=parsed;
#ifdef EIDOLON_AP_EXEC
                    time_given=1;
#endif
                } else memory=parsed;
            } else { launch_usage(); return; }
            p=end;
            continue;
        }
        if(!have_path) {
            if(n>GU_ARG_BYTES_MAX) { launch_refused("path-too-long"); return; }
            if(n<6) { launch_refused("path-outside-work"); return; }
            for(unsigned i=0;i<n;i++) path[i]=p[i];
            path[n]=0;
            argv[argc++]=path;
            have_path=1;
        } else {
            if(argc==GU_ARG_COUNT_MAX || n>GU_ARG_BYTES_MAX) { launch_refused("over-budget"); return; }
            for(unsigned i=0;i<n;i++) argument[argc][i]=p[i];
            argument[argc][n]=0;
            argv[argc]=argument[argc];
            ++argc;
        }
        p=at;
    }
    if(!have_path) { launch_usage(); return; }
#ifdef EIDOLON_CONVERSATION
    if((granted&GU_CAP_CONVERSATION) && ((granted&(GU_CAP_SPAWN|GU_CAP_THREADS)) || nwrites
#ifdef EIDOLON_AP_EXEC
       || ap_slot || child_ap || pool
#endif
       )) { launch_refused("conversation-needs-unshared-launch"); return; }
#endif
#ifdef EIDOLON_MODEL_LINK
    if((granted&GU_CAP_MODEL) && ((granted&(GU_CAP_SPAWN|GU_CAP_THREADS))
#ifdef EIDOLON_AP_EXEC
        || ap_slot || child_ap || pool
#else
        || detach
#endif
        )) {
        launch_refused("model-needs-unshared-launch"); return;
    }
#endif
#ifdef EIDOLON_AP_EXEC
    if((cpu_ms && !resident) ||
       (resident && (!detach || time_given || ap_slot || child_ap || pool ||
                     (granted&(GU_CAP_SPAWN|GU_CAP_THREADS))))) {
        launch_refused("invalid-resident-options"); return;
    }
    {
        for(unsigned i=0;i<DETACHED_ROOTS;i++)
            if(!background[i].id && !background[i].sandbox.launch.retain_frames) {
                root=&background[i];
                break;
            }
        if(!root || background_serial==UINT64_MAX) { launch_refused("background-slots"); return; }
        s=&root->sandbox;
    }
    if(pool && (pool_has_quota_carve(pool,0) || pool_carves(pool,0))) {
        launch_refused("core-pool-has-live-carve"); return;
    }
    if(pool && (ap_slot || child_ap)) { launch_refused("conflicting-cpu-placement"); return; }
    if(detach && (granted&GU_CAP_INPUT)) { launch_refused("use-run-for-interactive-input"); return; }
#endif
#ifndef EIDOLON_NATIVE_BROKER_FS
    if(nwrites) { launch_refused("capability-not-granted"); return; }
#endif
    /* The draft belongs to the controller's foreground sandbox, and the
       process scheduler does not seal one, so a write grant needs a plain
       foreground launch. */
    if(nwrites && (s!=&worker_sandbox || (granted&(GU_CAP_SPAWN|GU_CAP_THREADS))
#ifdef EIDOLON_AP_EXEC
                   || root || ap_slot || child_ap || pool
#endif
                   )) { launch_refused("write-needs-foreground-launch"); return; }
    clear(&s->launch,sizeof(s->launch));
    if(!prefix(path,"/work/")) { launch_refused("path-outside-work"); return; }
    if(!boot_clock.calibrated) { launch_refused("time-source-unavailable"); return; }
    if(worker_draft_pending(s)) { launch_refused("worker-draft-pending"); return; }
    uint64_t lease=0;
    efs_info file;
    const efs_rc opened=efs_lease_open(&fs,path,&lease,&file);

    if(opened) {
        launch_refused(opened==EFS_STATE?"storage-unavailable":"file-unavailable");
        return;
    }
    launch_pin pin;
    pin.generation=efs_generation(&fs);
    const efs_rc pinned=efs_target_file(&fs,path,&pin.target);
    if(pinned!=EFS_OK) {
        (void)efs_lease_close(&fs,lease);
        /* A pin needs stable object identities: a volume still on
           sequential identities cannot be pinned, which is not the same
           as the file being absent. */
        launch_refused(pinned==EFS_UNSUPPORTED?"identity-unavailable":"file-unavailable");
        return;
    }
    gu_static_elf_info layout;
    const int oversize=file.size>GU_RT_STATIC_ELF_FILE_MAX;
    const gu_elf_check checked=oversize?GU_ELF_INVALID:
        gu_rt_inspect_static_read(elf_check_read,&lease,(size_t)file.size,&layout);
    if(checked==GU_ELF_IO) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("storage-error");
        return;
    }
    if(checked!=GU_ELF_OK) {
        (void)efs_lease_close(&fs,lease);
        launch_refused(oversize?"file-too-large":"unsupported-layout");
        return;
    }
    /* Zero-filled statics are mapped under the memory budget. */
    if(layout.mapped_pages>FP_NATIVE_IMAGE_FRAMES || (uint64_t)layout.static_pages*PAGE>memory) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("over-budget");
        return;
    }
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_rebind) { launch_fixture_rebind=0; launch_rebind(path); }
#endif
    if(launch_changed(&pin,path)) {
        (void)efs_lease_close(&fs,lease);
        launch_refused("changed-since-check");
        return;
    }
    for(unsigned i=0;i<nfiles;i++) {
        uint64_t file_lease=0;
        efs_info info;
        if(!prefix(file_path[i],"/work/") || efs_lease_open(&fs,file_path[i],&file_lease,&info)!=EFS_OK) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        s->launch.files[i].handle=i+1;
        s->launch.files[i].lease=file_lease;
        ++s->launch.nfiles;
    }
    s->launch.next_handle=s->launch.nfiles;
    if(ndirs) {
        /* Resolved once: the grant is this directory object at this
           binding, under /work/, on a volume with stable identities. */
        const size_t dn=dir_name_length(dir_path);
        if(!prefix(dir_path,"/work/") || !dn || dir_path[dn-1]=='/' ||
           efs_target_directory(&fs,dir_path,&s->launch.dir.target)!=EFS_OK) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        bytes(s->launch.dir.anchor,dir_path,dn+1);
        s->launch.dir.handle=++s->launch.next_handle;
    }
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(nwrites) {
        /* One existing, singly bound file under /work/, by identity. */
        if(!prefix(write_path,"/work/") || efs_single_file(&fs,0,write_path)!=EFS_OK ||
           efs_target_file(&fs,write_path,&s->launch.write.target)!=EFS_OK ||
           !nf_target_writable(&fs,&s->launch.write.target)) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("capability-not-granted");
            return;
        }
        s->launch.write.handle=++s->launch.next_handle;
    }
#endif
#if EIDOLON_LAUNCH_TEST
    launch_payload_reads=0;
#endif
    s->launch.read=launch_payload_reader;
    s->launch.exec_lease=lease;
    s->launch.ctx=&s->launch.exec_lease;
    s->launch.size=(size_t)file.size;
    s->launch.args=argv;
    s->launch.argc=argc;
    s->launch.time_ms=time_ms;
#ifdef EIDOLON_AP_EXEC
    if(resident) s->launch.time_ms=0;
#endif
    s->launch.memory_bytes=memory;
#ifdef EIDOLON_MODEL_LINK
    s->launch.model_wait_seconds=(unsigned)model_wait;
#endif
    s->launch.granted=granted|(s->launch.nfiles?GU_CAP_FILE_READ:0)|
                      (s->launch.dir.handle?GU_CAP_DIR_READ:0)|
                      (s->launch.write.handle?GU_CAP_FILE_WRITE:0);
#ifdef EIDOLON_CONVERSATION
    bytes(s->launch.conversation_author,pin.target.object.bytes,sizeof(s->launch.conversation_author));
#endif
    s->launch.frame_parent=FRAME_SEED_NATIVE_PARENT;
    s->launch.managed=(granted&(GU_CAP_SPAWN|GU_CAP_THREADS))!=0;
#ifdef EIDOLON_AP_EXEC
    s->launch.ap_slot=ap_slot;
    s->launch.child_ap=child_ap?child_ap:ap_slot;
    if(ap_slot || pool) s->launch.managed=1;
    s->launch.pool=pool;
    s->launch.weight=1;
    s->launch.detached=(unsigned)(root!=0);
    if(root) s->launch.managed=1;
#endif
    launch_caps(&s->launch);
    s->launch.status=0;
    s->launch.reason=0;
    s->launch.maps_denied=0;
    const uint64_t now_ns=clk_monotonic_ns(&boot_clock);
    const uint64_t interval_ns=time_ms*UINT64_C(1000000);
    if(interval_ns>UINT64_MAX-now_ns) {
        (void)launch_release_files(s);
        (void)efs_lease_close(&fs,lease);
        launch_refused("time-budget-unavailable");
        return;
    }
    s->launch.deadline_ns=now_ns+interval_ns;
    s->launch.cpu_left_ns=interval_ns;
#ifdef EIDOLON_AP_EXEC
    if(resident) {
        s->launch.resident_ticks=(cpu_ms?cpu_ms:GU_RESIDENT_CPU_DEFAULT_MS)*1000000u/CP_TICK_NS;
        s->launch.resident_epoch=UINT64_MAX;
        s->launch.resident_since_ns=now_ns;
        s->launch.deadline_ns=0;
    }
#endif
    s->launch.active=1;
    s->launch.root=s;
    const uint64_t generation=pin.generation;
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_LAUNCH_BEGIN path="); serial_write(path);
    serial_write(" argc="); serial_dec(argc,1);
    serial_write(" pages="); serial_dec(layout.mapped_pages,1);
    serial_write(" caps="); serial_dec(s->launch.ncaps,1);
    serial_write(" generation="); serial_hex_width(generation,4);
    serial_write("\n");
    KLOG_END();
#ifdef EIDOLON_AP_EXEC
    if(root) {
        root->cursor=0;
        uint64_t lead=UINT64_MAX;
        for(unsigned i=0;i<DETACHED_ROOTS;i++)
            if(background[i].id && background[i].sandbox.launch.pool==pool &&
               background[i].sandbox.launch.tree_virtual_time<lead)
                lead=background[i].sandbox.launch.tree_virtual_time;
        if(lead!=UINT64_MAX) s->launch.tree_virtual_time=lead;
        root->generation=generation;
        root->id=++background_serial;
        if(!worker_begin(s,&root->thread,0)) {
            worker_release(s,0);
            background_finish(root);
            return;
        }
        s->launch.args=0;
        serial_write("EIDOLON_BG_START id="); serial_dec(root->id,1); serial_write("\n");
        return;
    }
#endif
    worker(0);
    s->launch.active=0;
    const int released=launch_release_files(s);
    const int closed=(efs_lease_close(&fs,lease)!=EFS_OK) || !released;
    if(closed && !s->launch.reason) s->launch.reason="storage-error";
    launch_report(s,generation);
    if(closed) {
        KLOG_BEGIN(LOG_STORAGE,LOG_WARN);
        serial_write("EIDOLON_LAUNCH_PIN_LOST reason=storage-error\n");
        KLOG_END();
    }
    clear(&s->launch,sizeof(s->launch));
}
