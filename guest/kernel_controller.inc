/* The controller's `commit`: publish the worker's sealed draft and end its
   storage session. A worker's in-shell publish request reaches the same code
   only after the person at the console approves it. */
static void controller_commit(void) {
#ifdef EIDOLON_NATIVE_BROKER_FS
    KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
    native_fs_command("commit");
    KLOG_END();
#else
    int rc=worker_sandbox.tx.value && worker_sandbox.sealed?es_publish(&svc,worker_sandbox.owner,worker_sandbox.tx,0,0):ES_DENIED;
    KLOG_BEGIN(LOG_STORAGE,rc?LOG_WARN:LOG_INFO);
    if(rc) { serial_write("EIDOLON_GUEST_NOT_PUBLISHED rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); }
    else { serial_write("EIDOLON_GUEST_PUBLISHED generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n"); }
    KLOG_END();
    sandbox_discard(&worker_sandbox);
#endif
}
void efs_fixture(efs_device d,const uint8_t id[16]) {
#ifdef EIDOLON_GUEST_NATIVE
    native_time_boot();
#endif
#ifdef EIDOLON_NATIVE_BROKER
    if(!platform() || !b_service_start(&fs,d,id)) {
#else
    if(efs_mount_expected(&fs,d,id) || !platform()) {
#endif
        serial_write("EIDOLON_GUEST_SETUP_FAIL\n"); eidolon_park();
    }
#ifdef EIDOLON_GUEST_NATIVE
#ifdef EIDOLON_RESTORE_POINTS
    efs_track_history(&fs,1);
#endif
    /* Settings first, so the log.console level applies to the routing report. */
    settings_boot();
#ifdef EIDOLON_LAUNCH_RESIDENT
    limits_boot();
#endif
    crash_boot();
    irq_boot();
#endif
#if defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_NATIVE_BROKER)
    gk_bind_storage(&fs);
#endif
    es_bind(&svc,&fs);
#ifdef EIDOLON_AP_EXEC
    core_pools.usable=ap_pool_mask();
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    serial_write("EIDOLON_NATIVE_STORAGE brokered receipts=rolling-64\n");
#elif defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_NATIVE_BROKER)
    serial_write("EIDOLON_NATIVE_STORAGE direct no-broker-receipts\n");
#endif
#ifdef EIDOLON_AP_EXEC
    job_restart_boot();
#endif
#if defined(EIDOLON_MODEL_LINK) && defined(EIDOLON_CONVERSATION)
    model_init();
#endif
    serial_write("EIDOLON_GUEST_READY x64 serial controller\n");
    while(1) {
#ifdef EIDOLON_AP_EXEC
        (void)background_tick();
#endif
        char cmd[GU_LINE_BYTES];
        unsigned n=line(cmd,sizeof(cmd),console_echo,0,"eidolon> ");
        if(n==GU_LINE_BYTES) { serial_write("line too long\n"); continue; }
        if(n>=sizeof(cmd)) continue;
#ifdef EIDOLON_GUEST_NATIVE
        klog_command=0;
        if(*cmd) {
            /* Commands, not their output, go to the log; output that
               matters is logged where it is printed. */
            KLOG_BEGIN(LOG_CONSOLE,LOG_DEBUG);
            const uint8_t *c=(const uint8_t *)cmd;
            for(const char *p="command ";*p;p++) log_byte(&klog,(uint8_t)*p);
            while(*c) log_byte(&klog,*c++);
            log_byte(&klog,'\n');
            KLOG_END();
        }
        klog_command=1; /* what this command logs is its reply */
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        /* Package maintenance is still a controller operation. Fence it
           before touching storage, not around its nested health worker. */
        if((equals(cmd,"eid") || prefix(cmd,"eid ") || prefix(cmd,"install") || prefix(cmd,"activate") ||
            prefix(cmd,"remove ") || prefix(cmd,"recode ") || prefix(cmd,"object-") ||
            equals(cmd,"pkg list") || prefix(cmd,"pkg show ") || prefix(cmd,"pkg why ")) &&
           !b_service_fs_ready()) {
            serial_write("EIDOLON_NATIVE_FS_STORAGE fenced controller request\n");
            continue;
        }
#endif
        if(equals(cmd,"echo off") || equals(cmd,"echo on")) {
            console_echo=equals(cmd,"echo on");
            serial_write(console_echo?"console echo on\n":"console echo off\n");
        }
        else if(equals(cmd,"eid")) worker(0);
#ifdef EIDOLON_MODEL_LINK
        else if(equals(cmd,"eid --grant model")) {
            model_shell_wait=setting_get(&gk_settings,SET_MODEL_WAIT_SECONDS,SETTINGS_SYSTEM,0);
            model_shell_next=0;
            worker(0);
            model_shell_wait=0;
        }
#endif
#ifdef EIDOLON_GUEST_NATIVE
        else if(prefix(cmd,"eid ")) sandbox_worker(cmd+4);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(prefix(cmd,"eid-cap ")) native_cap_worker(cmd+8,0);
        else if(prefix(cmd,"eid-cap-rw ")) native_cap_worker(cmd+11,1);
        else if(prefix(cmd,"eid-cap-dir ")) native_dir_worker(cmd+12,0);
        else if(prefix(cmd,"eid-working-copy ")) native_dir_worker(cmd+17,1);
        else if(prefix(cmd,"working-copy ")) working_copy_command(cmd);
#endif
#if defined(EIDOLON_NATIVE_BROKER) && EIDOLON_NATIVE_BROKER_TEST
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"fs-working-copy-lost-prepare") || equals(cmd,"fs-working-copy-lost-select") ||
                equals(cmd,"fs-working-copy-park-prepare") || equals(cmd,"fs-working-copy-park-select")) {
            ws_test_park=prefix(cmd,"fs-working-copy-park-");
            ws_test_fence=(equals(cmd,"fs-working-copy-lost-prepare") ||
                           equals(cmd,"fs-working-copy-park-prepare"))?1:2;
            serial_write("EIDOLON_WORKING_COPY_FIXTURE armed save/drop fence\n");
        }
        else if(equals(cmd,"fs-dir-test-rebind")) {
            /* Independently publish a replacement binding while the trusted
               controller is retaining a sealed, memory-only directory log. */
            int rc=!worker_sandbox.dir_draft.sealed || !b_service_fs_ready()?EFS_STATE:efs_begin(&fs,"/");
            if(!rc) {
                rc=efs_rename(&fs,"/work/project","/work/retired");
                if(!rc) rc=efs_create(&fs,"/work/project",EFS_DIR);
                if(!rc) rc=efs_commit(&fs,0,0);
                efs_discard(&fs);
            }
            serial_write(rc?"EIDOLON_NATIVE_FS_FIXTURE directory rebind refused\n":
                            "EIDOLON_NATIVE_FS_FIXTURE directory rebound\n");
        }
        else if(equals(cmd,"fs-broker-test-bad")) b_service_fixture_swap(3);
        else if(equals(cmd,"fs-broker-test-good")) b_service_fixture_swap(2);
        else if(equals(cmd,"fs-cap-test-rebind")) {
            /* Test image only. Publish a separate namespace generation so
               receipt replay is tested against a genuinely changed binding. */
            int rc=worker_draft_pending(&worker_sandbox) || !b_service_fs_ready()?EFS_STATE:efs_begin(&fs,"/");
            if(!rc) {
                rc=efs_rename(&fs,"/work/start","/work/moved");
                if(!rc) rc=efs_create(&fs,"/work/start",EFS_FILE);
                if(!rc) rc=efs_replace(&fs,"/work/start","replacement",11);
                if(!rc) rc=efs_commit(&fs,0,0);
                efs_discard(&fs);
            }
            serial_write(rc?"EIDOLON_NATIVE_FS_FIXTURE rebind refused\n":"EIDOLON_NATIVE_FS_FIXTURE rebound\n");
        } else if(equals(cmd,"fs-cut-after")) {
            fs_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after write\n");
        } else if(equals(cmd,"fs-cap-cut-after")) {
            fs_cap_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after capability read\n");
        } else if(equals(cmd,"fs-package-cut-after")) {
            fs_package_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after package read\n");
        } else if(equals(cmd,"fs-commit-cut-before")) {
            fs_commit_cut=B_BEFORE; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed before publication\n");
        } else if(equals(cmd,"fs-commit-cut-after")) {
            fs_commit_cut=B_AFTER; serial_write("EIDOLON_NATIVE_FS_FIXTURE armed after commit\n");
        }
#endif
#ifndef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"journal-fixture-lose-root")) {
            b_service_fixture_lose_root();
            serial_write("EIDOLON_JOURNAL_FIXTURE armed remount\n");
        }
#endif
        else if(equals(cmd,"journal-cut-after")) {
            broker_cut=B_AFTER; serial_write("EIDOLON_JOURNAL_FIXTURE armed after publication\n");
        } else if(equals(cmd,"journal-cut-before")) {
            broker_cut=B_BEFORE; serial_write("EIDOLON_JOURNAL_FIXTURE armed before publication\n");
        }
#endif
#ifdef EIDOLON_GUEST_LUAU
        else if(equals(cmd,"pkg runtime")) {
            serial_write("EIDOLON_PKG_RUNTIME profile="); serial_write(package_profile()); serial_write("\n");
        }
        else if(equals(cmd,"pkg read-stats")) {
            serial_write("verified="); serial_hex(package_verified);
            serial_write(" continuation="); serial_hex(package_continued); serial_write("\n");
        }
        else if(equals(cmd,"pkg list")) package_query(0,PK_QUERY_LIST);
        else if(prefix(cmd,"pkg show ")) package_query(cmd+9,PK_QUERY_SHOW);
        else if(prefix(cmd,"pkg why ")) package_query(cmd+8,PK_QUERY_PINS);
        else if(prefix(cmd,"install-checked-for ")) package_checked_for(cmd+20,0);
        else if(prefix(cmd,"activate-checked-for ")) package_checked_for(cmd+21,1);
        else if(prefix(cmd,"install-checked ")) package_command(cmd+16,0,0,1);
        else if(prefix(cmd,"activate-checked ")) package_command(cmd+17,0,1,1);
#ifdef EIDOLON_PKG_OBJECTS
        else if(prefix(cmd,"remove ")) package_retire(cmd+7);
#ifdef EIDOLON_PKG_RECODE
        else if(prefix(cmd,"recode ")) object_command(cmd+7,0,0);
        else if(prefix(cmd,"object-hold ")) object_command(cmd+12,1,0);
        else if(prefix(cmd,"object-check ")) object_command(cmd+13,2,0);
        else if(equals(cmd,"object-finish")) object_command(0,3,0);
        else if(equals(cmd,"object-drop")) object_command(0,4,0);
#if EIDOLON_PKG_TEST
        else if(prefix(cmd,"recode-cut ")) object_command(cmd+11,0,1);
#endif
#endif
#if defined(EIDOLON_PKG_CODECS) && EIDOLON_PKG_TEST
        else if(equals(cmd,"codecspin")) { codec_spin=1; serial_write("EIDOLON_CODEC_TIMER_ARMED\n"); }
#endif
#ifdef EIDOLON_PKG_RECODE
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install / activate NAME VERSION | remove NAME VERSION | recode SHA256 LABEL | object-hold / object-check SHA256 | object-finish | object-drop | install-checked-for / activate-checked-for PROFILE NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#else
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install / activate NAME VERSION | install-checked / activate-checked NAME VERSION [CHECK] | remove NAME VERSION | install-checked-for / activate-checked-for PROFILE NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#endif
#endif
        else if(prefix(cmd,"install ")) package_command(cmd+8,0,0,0);
        else if(prefix(cmd,"activate ")) package_command(cmd+9,0,1,0);
#if EIDOLON_PKG_TEST
        else if(prefix(cmd,"installcut ")) package_command(cmd+11,1,0,0);
        else if(prefix(cmd,"install-checked-cut ")) package_command(cmd+20,1,0,1);
#endif
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | pkg list / show / why / read-stats / runtime | install NAME VERSION | activate NAME VERSION | install-checked / activate-checked NAME VERSION [CHECK] | generation" NATIVE_HELP " | reboot\n");
#else
        else if(equals(cmd,"help")) serial_write("echo on / off | eid | commit | discard | generation" NATIVE_HELP " | reboot\n");
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
        else if(equals(cmd,"commit")) controller_commit();
        else if(equals(cmd,"lineage") || prefix(cmd,"commit ") || prefix(cmd,"receipt ")) {
            KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
            native_fs_command(cmd);
            KLOG_END();
        }
#else
        else if(equals(cmd,"commit")) controller_commit();
#endif
#ifdef EIDOLON_GUEST_NATIVE
        else if(equals(cmd,"time")) time_report("time ");
        else if(equals(cmd,"entropy")) entropy_command();
        else if(equals(cmd,"namespace enable")) {
            KLOG_BEGIN(LOG_STORAGE,LOG_INFO); namespace_enable(); KLOG_END();
        }
        else if(equals(cmd,"timestamps enable")) {
            KLOG_BEGIN(LOG_STORAGE,LOG_INFO); timestamps_enable(); KLOG_END();
        }
        else if(prefix(cmd,"stat ")) stat_command(cmd+5);
        else if(equals(cmd,"ls")) list_command("/work",0);
        else if(equals(cmd,"ls --ids")) list_command("/work",1);
        else if(prefix(cmd,"ls --ids ")) list_command(cmd+9,1);
        else if(prefix(cmd,"ls ")) list_command(cmd+3,0);
        else if(equals(cmd,"find")) find_command("");
        else if(prefix(cmd,"find ")) find_command(cmd+5);
        else if(equals(cmd,"elf check")) serial_write("usage: elf check /work/PATH\n");
        else if(prefix(cmd,"elf check ")) elf_check_command(cmd+10);
#ifdef EIDOLON_LAUNCH_RESIDENT
#ifdef EIDOLON_CONVERSATION
        else if(equals(cmd,"conversation") || prefix(cmd,"conversation ")) conversation_command(cmd+12);
#endif
        else if(equals(cmd,"limits") || prefix(cmd,"limits ")) limits_command(cmd+6);
        else if(equals(cmd,"run")) launch_usage();
        else if(prefix(cmd,"run ")) run_command(cmd+4,0);
#ifdef EIDOLON_BUILD_HANDOFF
        else if(equals(cmd,"handoff") || prefix(cmd,"handoff ")) handoff_command(cmd+7);
        else if(equals(cmd,"put") || prefix(cmd,"put ")) {
            const char *fenced=maintenance_fenced();
            if(fenced) put_refuse(fenced); else put_command(cmd+3);
        }
#endif
#ifdef EIDOLON_AP_EXEC
        else if(prefix(cmd,"start ")) run_command(cmd+6,1);
        else if(equals(cmd,"jobs")) background_list();
        else if(prefix(cmd,"forget ")) job_forget(cmd+7);
        else if(prefix(cmd,"pool ")) pool_command(cmd+5);
#ifdef EIDOLON_AP_EXEC_TEST
        else if(prefix(cmd,"test-ap-stall ")) {
            uint64_t slot=0;
            const char *arg=cmd+14;
            if(pool_value(&arg,&slot) && !*arg && slot && slot<=ap_resident_count() &&
               !ap_slices[slot-1].offline && !ap_slices[slot-1].owner) {
                stall_test_slot=(unsigned)slot;
                serial_write("EIDOLON_AP_STALL_ARMED\n");
            } else serial_write("EIDOLON_AP_STALL_REFUSED\n");
        }
#endif
        else if(prefix(cmd,"end ")) background_end(cmd+4);
        else if(prefix(cmd,"revoke ")) background_revoke(cmd+7);
        else if(prefix(cmd,"input ")) background_input(cmd+6,0);
        else if(prefix(cmd,"key ")) background_input(cmd+4,1);
#endif
        else if(equals(cmd,"launch receipts")) launch_receipts_command();
        else if(equals(cmd,"recordings")) recordings_command();
        else if(prefix(cmd,"recording ")) recording_command(cmd+10);
        else if(prefix(cmd,"replay ")) replay_command(cmd+7);
#if EIDOLON_LAUNCH_TEST
        else if(equals(cmd,"launch-cut-rebind")) {
            launch_fixture_rebind=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed rebind after check\n");
        }
        else if(equals(cmd,"launch-cut-read")) {
            launch_fixture_payload_fail=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed segment read failure\n");
        }
        else if(equals(cmd,"launch-cut-dir-replace")) {
            launch_fixture_dir_replace=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed replace after directory open\n");
        }
        else if(equals(cmd,"launch-cut-dir-move")) {
            launch_fixture_dir_move=1;
            serial_write("EIDOLON_LAUNCH_FIXTURE armed move of the granted directory\n");
        }
#endif
#endif
        else if(prefix(cmd,"identity ")) identity_command(cmd+9);
        else if(equals(cmd,"log") || prefix(cmd,"log ")) log_command(cmd);
        else if(equals(cmd,"interrupts")) interrupts_command();
        else if(equals(cmd,"storage")) storage_command();
        else if(equals(cmd,"memory")) memory_command();
        else if(equals(cmd,"crash") || prefix(cmd,"crash ")) crash_command(cmd);
        else if(equals(cmd,"settings") || equals(cmd,"settings reset") || prefix(cmd,"settings sandbox ") || prefix(cmd,"set ") || prefix(cmd,"unset "))
            settings_command(cmd);
        else if(equals(cmd,"keyboard layout")) keyboard_command("");
        else if(prefix(cmd,"keyboard layout ")) keyboard_command(cmd+16);
#endif
#ifdef EIDOLON_RESTORE_POINTS
        else if(equals(cmd,"history")) restore_history();
        else if(prefix(cmd,"undo ")) restore_undo(cmd+5);
#endif
        else if(equals(cmd,"discard")) { sandbox_discard(&worker_sandbox); serial_write("draft discarded\n"); }
        else if(equals(cmd,"generation")) {
            serial_write("generation "); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        } else if(equals(cmd,"reboot")) {
            sandbox_discard(&worker_sandbox);
#ifdef EIDOLON_GUEST_NATIVE
            if(setting_get(&gk_settings,SET_LOG_AUTOSAVE,SETTINGS_SYSTEM,0)) {
                log_text(&klog,LOG_KERNEL,LOG_INFO,"reboot requested");
                log_save();
            }
#endif
            x86_out8(0xcf9,6); eidolon_park();
        }
        else if(*cmd) serial_write("unknown command\n");
    }
}
