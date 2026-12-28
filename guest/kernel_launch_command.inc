static void run_launch(const char *cmd,int detach
#ifdef EIDOLON_AP_EXEC
                       ,kept_job *restart
#endif
                       ) {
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
    uint64_t time_ms=limits.value[LIM_DEFAULT], memory=limits.value[LIM_MEMORY];
    uint64_t granted=GU_CAP_CONSOLE;
#ifdef EIDOLON_RESTORE_POINTS
    char profile[SETTINGS_SANDBOX_NAME+1]={0};
#endif
#ifdef EIDOLON_HOST_TOOLS
    unsigned tool_kind=0;
#endif
#ifdef EIDOLON_MODEL_LINK
    /* The system setting, unless this launch names its own. */
    uint64_t model_wait=setting_get(&gk_settings,SET_MODEL_WAIT_SECONDS,SETTINGS_SYSTEM,0);
#endif
    const char *p=cmd;
    int have_path=0;
    unsigned record_flag=0; /* replay R1: 1 --record, 2 --no-record */
    unsigned cpu_mode=GU_MEDIATE_VIRTUAL, cpu_flag=0; /* replay R4.4: --cpu */
#ifdef EIDOLON_AP_EXEC
    unsigned ap_slot=0,child_ap=0,pool=0;
    unsigned resident=0,time_given=0,cpu_ms=0,keep=0;
#endif
    for(;;) {
        while(*p==' ') ++p;
        if(!*p) break;
        const char *at=p;
        while(*at && *at!=' ') ++at;
        const unsigned n=(unsigned)(at-p);
        if(!have_path && n>2 && p[0]=='-' && p[1]=='-') {
            if(launch_is(p,n,"--record") || launch_is(p,n,"--no-record")) {
                const unsigned flag=launch_is(p,n,"--record")?1:2;
                if(record_flag && record_flag!=flag) { launch_refused("invalid-option"); return; }
                record_flag=flag;
                p=at;
                continue;
            }
#ifdef EIDOLON_AP_EXEC
            if(launch_is(p,n,"--keep")) {
                keep=1;
                p=at;
                continue;
            }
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
#ifdef EIDOLON_HOST_TOOLS
                    else if(!tool_kind && launch_is(item,len,"tool:lub-test")) {
                        granted|=GU_CAP_TOOL; tool_kind=GU_TOOL_LUB_TEST;
                    } else if(!tool_kind && launch_is(item,len,"tool:boot")) {
                        granted|=GU_CAP_TOOL; tool_kind=GU_TOOL_BOOT;
                    }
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
#ifdef EIDOLON_RESTORE_POINTS
            } else if(launch_is(p,n,"--profile")) {
                if(profile[0] || !vn || vn>SETTINGS_SANDBOX_NAME) {
                    launch_refused("invalid-profile"); return;
                }
                bytes(profile,value,vn); profile[vn]=0;
                if(!settings_sandbox_name_valid(profile)) { launch_refused("invalid-profile"); return; }
#endif
            } else if(launch_is(p,n,"--cpu")) {
                /* Replay R4.4: the CPU the program sees (runtime.h). */
                if(cpu_flag) { launch_refused("invalid-option"); return; }
                if(launch_is(value,vn,"native")) cpu_mode=GU_MEDIATE_NATIVE;
                else if(launch_is(value,vn,"virtual")) cpu_mode=GU_MEDIATE_VIRTUAL;
                else if(launch_is(value,vn,"exact")) cpu_mode=GU_MEDIATE_EXACT;
                else { launch_refused("invalid-option"); return; }
                cpu_flag=1;
            } else if(launch_is(p,n,"--time") || launch_is(p,n,"--memory")) {
                uint64_t parsed=0;
                const uint64_t limit=launch_is(p,n,"--time")?limits.value[LIM_MAX]:
                                                              limits.value[LIM_MEMORY_MAX];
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
    if(limits_unreadable) { launch_refused("limits-unreadable"); return; }
    /* Replay R1: whether this launch is recorded. --no-record always
       wins; a system lock forces the system value and refuses --record
       against it; otherwise --record, then the sandbox profile, then the
       system setting. */
    const unsigned record_locked=setting_get(&gk_settings,SET_REPLAY_RECORD_LOCKED,SETTINGS_SYSTEM,0)!=0;
    const unsigned record_system=setting_get(&gk_settings,SET_REPLAY_RECORD,SETTINGS_SYSTEM,0)!=0;
    if(record_flag==1 && record_locked && !record_system) { launch_refused("recording-locked"); return; }
    unsigned record=record_flag==2?0:record_flag==1?1:record_system;
    if(rp.active) record=0; /* a replay is not recorded again */
    replay_budgets(&time_ms,&memory);
#ifdef EIDOLON_RESTORE_POINTS
    if(!record_flag && !record_locked && profile[0]) {
        settings layer;
        size_t got;
        if(sandbox_settings_read(profile,&layer,&got)==EFS_OK)
            record=setting_for_sandbox(&gk_settings,&layer,SET_REPLAY_RECORD,0)!=0;
    }
#endif
    /* R4.4: a recording promises the virtual CPU. Asked for together with
       the native CPU, the launch is refused; a recording that only a
       setting turned on is dropped, and the launch says so. */
    if(record && cpu_mode==GU_MEDIATE_NATIVE) {
        if(record_flag==1 || (rp.active)) { launch_refused("record-needs-virtual-cpu"); return; }
        serial_write("EIDOLON_RECORDING_REFUSED reason=cpu-native\n");
        record=0;
    }
    if(rp.active && cpu_mode==GU_MEDIATE_NATIVE) { launch_refused("record-needs-virtual-cpu"); return; }
#ifdef EIDOLON_HOST_TOOLS
    if(tool_kind && (!detach || !resident || ap_slot || child_ap || pool ||
                    (granted&(GU_CAP_SPAWN|GU_CAP_THREADS)))) {
        launch_refused("tool-needs-unshared-resident"); return;
    }
#endif
#ifdef EIDOLON_CONVERSATION
    if((granted&GU_CAP_CONVERSATION) && ((granted&(GU_CAP_SPAWN|GU_CAP_THREADS))
#ifdef EIDOLON_RESTORE_POINTS
       || (nwrites && !resident)
#else
       || nwrites
#endif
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
    kept_job *keep_slot=0;
    kept_job capture;
    if((keep && !resident) || (restart && !keep)) {
        launch_refused("keep-needs-resident"); return;
    }
    if(keep) {
        const char *why=restart?0:job_table_current();
        if(why || !job_table_ready || maintenance_fenced() || fs.mount_serial!=job_table_mount) {
            launch_refused(why?why:"kept-storage-unavailable"); return;
        }
        if(restart) {
            if(restart->restarts==GU_JOB_NOT_KEPT-1) {
                launch_refused("restart-count-exhausted"); return;
            }
            memory=restart->memory;
            cpu_ms=restart->cpu_ms<=GU_RESIDENT_CPU_MAX_MS?(unsigned)restart->cpu_ms:0;
            if(!cpu_ms || memory>limits.value[LIM_MEMORY_MAX]) {
                launch_refused("invalid-kept-budget"); return;
            }
#ifdef EIDOLON_MODEL_LINK
            model_wait=restart->model_wait;
            if(!model_wait || model_wait>GU_MODEL_WAIT_MAX_SECONDS) {
                launch_refused("invalid-kept-budget"); return;
            }
#endif
        } else {
            for(unsigned i=0;i<GU_KEPT_JOBS;i++)
                if(!job_table.jobs[i].id) { keep_slot=&job_table.jobs[i]; break; }
            if(!keep_slot || job_table.last_id==UINT64_MAX) {
                launch_refused("kept-job-limit"); return;
            }
        }
        clear(&capture,sizeof(capture));
        size_t len=0;
        while(cmd[len] && len<sizeof(capture.command)-1) ++len;
        if(cmd[len]) { launch_refused("invalid-kept-command"); return; }
        bytes(capture.command,cmd,len);
        capture.memory=memory;
        capture.cpu_ms=cpu_ms?cpu_ms:GU_RESIDENT_CPU_DEFAULT_MS;
#ifdef EIDOLON_MODEL_LINK
        capture.model_wait=model_wait;
#endif
    }
    if((cpu_ms && !resident) ||
       (resident && (!detach || time_given || ap_slot || child_ap || pool ||
                     (granted&(GU_CAP_SPAWN|GU_CAP_THREADS))))) {
        launch_refused("invalid-resident-options"); return;
    }
    /* A `run` with a write grant and nothing that needs the scheduler runs
       in the foreground sandbox, on this core, as on a one-processor
       kernel: the draft is the foreground sandbox's, and the controller
       seals it at the end (workbench U5). Everything else is a job. */
    const int foreground=nwrites && !detach && !resident && !ap_slot && !child_ap && !pool &&
                         !keep && !(granted&(GU_CAP_SPAWN|GU_CAP_THREADS));
    if(!foreground) {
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
#ifdef EIDOLON_RESTORE_POINTS
    if((profile[0] && !resident) || (nwrites && keep)) {
        launch_refused("invalid-resident-publication-options"); return;
    }
    if(nwrites && !resident && (s!=&worker_sandbox
#else
    if(nwrites && (s!=&worker_sandbox
#endif
                    || (granted&(GU_CAP_SPAWN|GU_CAP_THREADS))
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
        launch_refused(opened==EFS_STATE?"storage-unavailable":
#ifdef EIDOLON_AP_EXEC
                       restart && (opened==EFS_MISSING || opened==EFS_KIND)?"kept-executable-missing":
#endif
                       "file-unavailable");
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
#ifdef EIDOLON_AP_EXEC
    if(keep) {
        const char *err=0;
        if(file.size>GU_RT_STATIC_ELF_FILE_MAX)
            err=restart?"kept-executable-changed":"file-too-large";
        else if(!job_file_capture(&capture.executable,&pin.target,lease,file.size))
            err="storage-error";
        else if(restart && !job_same_file(&capture.executable,&restart->executable))
            err="kept-executable-changed";
        if(err) {
            (void)efs_lease_close(&fs,lease);
            launch_refused(err);
            return;
        }
    }
#endif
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
            launch_refused(
#ifdef EIDOLON_AP_EXEC
                restart?"kept-file-unavailable":
#endif
                "capability-not-granted");
            return;
        }
#ifdef EIDOLON_AP_EXEC
        if(keep) {
            efs_target target;
            const char *err=0;
            if(efs_target_file(&fs,file_path[i],&target)!=EFS_OK ||
               !job_file_capture(&capture.files[i],&target,file_lease,info.size)) err="kept-file-unavailable";
            else if(restart && !job_same_file(&capture.files[i],&restart->files[i])) err="kept-file-changed";
            if(err) {
                (void)efs_lease_close(&fs,file_lease);
                (void)launch_release_files(s);
                (void)efs_lease_close(&fs,lease);
                launch_refused(err);
                return;
            }
        }
#endif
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
#ifdef EIDOLON_AP_EXEC
        if(keep) {
            capture.directory=s->launch.dir.target;
            if(restart && !launch_same_target(&capture.directory,&restart->directory)) {
                (void)launch_release_files(s);
                (void)efs_lease_close(&fs,lease);
                launch_refused("kept-directory-changed");
                return;
            }
        }
#endif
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
        s->launch.write.capacity=setting_get(&gk_settings,SET_LAUNCH_DRAFT_BYTES,SETTINGS_SYSTEM,0);
#ifdef EIDOLON_RESTORE_POINTS
        if(resident) bytes(s->launch.publish_path,write_path,dir_name_length(write_path)+1);
#endif
    }
#endif
#if EIDOLON_LAUNCH_TEST
    launch_payload_reads=0;
#endif
#ifdef EIDOLON_RESTORE_POINTS
    bytes(s->launch.publish_profile,profile,sizeof(profile));
#endif
    s->launch.read=launch_payload_reader;
    s->launch.exec_lease=lease;
    s->launch.ctx=&s->launch.exec_lease;
    s->launch.size=(size_t)file.size;
    if(!replay_admit(s)) {
        (void)launch_release_files(s);
        (void)efs_lease_close(&fs,lease);
        launch_refused("image-differs");
        return;
    }
    s->launch.args=argv;
    s->launch.argc=argc;
    s->launch.time_ms=time_ms;
    s->launch.policy_revision=limits.revision;
    /* R4.4: a recorded launch runs exact (a replay too, in
       replay_mediation); one that asked for the native CPU is not
       recorded, and says so (launch_cpu_check, below). */
    s->launch.cpu_mode=record && cpu_mode!=GU_MEDIATE_NATIVE?GU_MEDIATE_EXACT:cpu_mode;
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
    s->launch.calls_rate=setting_get(&gk_settings,SET_LAUNCH_CALLS_PER_PERIOD,SETTINGS_SYSTEM,0);
    s->launch.output_rate=setting_get(&gk_settings,SET_LAUNCH_OUTPUT_PER_PERIOD,SETTINGS_SYSTEM,0);
    s->launch.managed=(granted&(GU_CAP_SPAWN|GU_CAP_THREADS))!=0;
#ifdef EIDOLON_AP_EXEC
    s->launch.job_start_count=GU_JOB_NOT_KEPT;
    if(keep) {
        capture.grants=s->launch.granted;
        int changed=0;
        for(unsigned i=0;restart && i<GU_LAUNCH_FILES_MAX;i++)
            if(!job_same_file(&capture.files[i],&restart->files[i])) changed=1;
        if(restart && (capture.grants!=restart->grants || changed ||
           !launch_same_target(&capture.directory,&restart->directory))) {
            (void)launch_release_files(s);
            (void)efs_lease_close(&fs,lease);
            launch_refused("kept-grants-changed");
            return;
        }
        s->launch.job_start_count=restart?restart->restarts+1:0;
    }
    s->launch.ap_slot=ap_slot;
    s->launch.child_ap=child_ap?child_ap:ap_slot;
    if(ap_slot || pool) s->launch.managed=1;
    s->launch.pool=pool;
    s->launch.weight=1;
    s->launch.detached=(unsigned)(root!=0);
    if(root) s->launch.managed=1;
#endif
#ifdef EIDOLON_HOST_TOOLS
    s->launch.tool_kind=tool_kind;
#endif
    launch_caps(&s->launch);
    replay_setup(s);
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
    REC_QUIET(1);
    const gu_elf_check guarded=gu_rt_guard_read(s->launch.read,s->launch.ctx,s->launch.size,&s->launch.guard);
    REC_QUIET(0);
    if(guarded!=GU_ELF_OK) {
        (void)launch_release_files(s);
        (void)efs_lease_close(&fs,lease);
        launch_refused(guarded==GU_ELF_IO?"storage-error":"invalid-elf");
        return;
    }
    replay_mediation(s);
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
    {
        /* Replay R4: the image's class, and the starts the guard covers. */
        const gu_guard *guard=&s->launch.guard;
        serial_write(guard->klass==GU_GUARD_GUARDED?" guard=guarded":
                     guard->klass==GU_GUARD_OVERFLOW?" guard=overflow":" guard=clean");
        serial_write(" guard-starts=");
        serial_dec(guard->count,1);
        serial_write(s->launch.cpu_mode==GU_MEDIATE_NATIVE?" cpu=native":
                     s->launch.cpu_mode==GU_MEDIATE_EXACT?" cpu=exact":" cpu=virtual");
    }
    serial_write("\n");
    KLOG_END();
    if(record) record_begin(s,path);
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
        if(keep) {
            if(restart) {
                ++restart->restarts;
            } else {
                capture.id=++job_table.last_id;
                bytes(keep_slot,&capture,sizeof(capture));
            }
            const char *err=job_table_store();
            if(err) {
                if(restart) --restart->restarts;
                else {
                    clear(keep_slot,sizeof(*keep_slot));
                    --job_table.last_id;
                }
                s->launch.reason="storage-error";
                worker_release(s,0);
                background_finish(root);
                launch_refused(err);
                return;
            }
            root->kept_id=restart?restart->id:capture.id;
            job_report(restart?"EIDOLON_KEPT_RESTART id=":"EIDOLON_KEPT_START id=",
                       root->kept_id," restarts=",s->launch.job_start_count);
        }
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

static void run_command(const char *cmd,int detach) {
    run_launch(cmd,detach
#ifdef EIDOLON_AP_EXEC
               ,0
#endif
               );
}

#ifdef EIDOLON_AP_EXEC
static void job_restart_boot(void) {
    const char *err=job_table_load();
    if(err) {
        serial_write("EIDOLON_KEPT_UNAVAILABLE reason="); serial_write(err); serial_write("\n");
        return;
    }
    for(unsigned i=0;i<GU_KEPT_JOBS && job_table_ready;i++) {
        kept_job *j=&job_table.jobs[i];
        if(!j->id) continue;
        job_report("EIDOLON_KEPT_ATTEMPT id=",j->id," previous-restarts=",j->restarts);
        run_launch(j->command,1,j);
    }
}
#endif
