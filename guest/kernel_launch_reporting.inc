#if EIDOLON_LAUNCH_TEST
static int launch_fixture_rebind;
static void launch_rebind(const char *path) {
    static const char other[]="#!/not-an-elf\n";
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=efs_replace(&fs,path,other,sizeof(other)-1);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    serial_write(rc?"EIDOLON_LAUNCH_FIXTURE rebind-refused\n":
                    "EIDOLON_LAUNCH_FIXTURE rebound\n");
}
#endif
static void launch_refused(const char *reason) {
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_LAUNCH_REFUSED reason="); serial_write(reason); serial_write("\n");
    KLOG_END();
}
static int launch_is(const char *s,unsigned n,const char *word) {
    unsigned i=0;
    while(i<n && word[i] && s[i]==word[i]) ++i;
    return i==n && !word[i];
}
static int launch_same_target(const efs_target *a,const efs_target *b) {
    for(unsigned i=0;i<16;i++)
        if(a->volume[i]!=b->volume[i] || a->lineage[i]!=b->lineage[i] ||
           a->root.bytes[i]!=b->root.bytes[i] || a->object.bytes[i]!=b->object.bytes[i]) return 0;
    return 1;
}
typedef struct { uint64_t generation; efs_target target; } launch_pin;
static int launch_changed(const launch_pin *pin,const char *path) {
    efs_target now;
    if(efs_generation(&fs)!=pin->generation) return 1;
    if(efs_target_file(&fs,path,&now)!=EFS_OK) return 1;
    return !launch_same_target(&pin->target,&now);
}
static const char *launch_end_name(const char *why) {
    if(!why) return "exit";
    if(equals(why,"timer") || equals(why,"timeout")) return "timeout";
    if(equals(why,"core-offline") || equals(why,"ended-by-console") || equals(why,"out-of-memory") || equals(why,"runtime-image") ||
       equals(why,"storage-error") || equals(why,"exit-status")) return why;
    return "fault";
}
static int launch_decimal(const char *s,unsigned n,uint64_t *out) {
    uint64_t v=0;
    if(!n) return 0;
    for(unsigned i=0;i<n;i++) {
        if(s[i]<'0' || s[i]>'9') return 0;
        if(v>(UINT64_MAX-(unsigned)(s[i]-'0'))/10) return 0;
        v=v*10+(unsigned)(s[i]-'0');
    }
    *out=v;
    return 1;
}
static void launch_report(gu_sandbox *sandbox,uint64_t generation) {
    const char *name=launch_end_name(sandbox->launch.reason);
    /* A replay is not a run for effect: its record is the replay report,
       and it takes no launch receipt. */
    static launch_receipt replayed;
    const int replaying=replay_active(sandbox);
    launch_receipt *r=replaying?&replayed:&launch_receipts[launch_serial%GU_LAUNCH_RECEIPTS];
    if(replaying) clear(r,sizeof(*r));
    else r->serial=++launch_serial;
    r->status=sandbox->launch.status;
    r->policy_revision=sandbox->launch.policy_revision;
    r->time_ms=sandbox->launch.time_ms;
    r->memory_bytes=sandbox->launch.memory_bytes;
    r->generation=(unsigned)generation;
    r->reason=name;
    r->maps_denied=sandbox->launch.maps_denied;
    r->throttled=sandbox->launch.throttled;
    r->recording=record_end(sandbox,name,r->serial);
    replay_finish(sandbox,name);
#ifdef EIDOLON_REPLAY_CHECK
    replay_report();
#endif
    KLOG_BEGIN(LOG_RECEIPTS,LOG_INFO);
#ifdef EIDOLON_RT_DEMAND
    for(unsigned i=0;i<8;i++)
        if(sandbox->launch.step_pages[i].count) {
            serial_write("EIDOLON_STEP_PROFILE page="); serial_hex_width(sandbox->launch.step_pages[i].page,16);
            serial_write(" stepped="); serial_dec(sandbox->launch.step_pages[i].count,1); serial_write("\n");
        }
#endif
    serial_write("EIDOLON_LAUNCH_END status="); serial_dec(sandbox->launch.status,1);
    serial_write(" reason="); serial_write(name);
    if(sandbox->launch.reason && equals(name,"fault")) {
        serial_write(" detail="); serial_write(sandbox->launch.reason);
    }
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.local_calls) {
        serial_write(" ap-local-calls="); serial_dec(sandbox->launch.local_calls,1);
    }
    if(sandbox->launch.bsp_overlap) serial_write(" bsp-ap-overlap=1");
    if(__atomic_load_n(&sandbox->launch.parallel,__ATOMIC_ACQUIRE)) serial_write(" parallel-threads=1");
    if(sandbox->launch.cores_used) {
        serial_write(" ap-mask="); serial_hex_width(sandbox->launch.cores_used,sandbox->launch.cores_used>255?4:2);
        if(sandbox->launch.ap_ticks) { serial_write(" ap-ticks="); serial_dec(sandbox->launch.ap_ticks,1); }
        if(sandbox->launch.borrowed_slices) {
            serial_write(" borrowed="); serial_dec(sandbox->launch.borrowed_slices,1);
        }
    }
#endif
    if(sandbox->launch.maps_denied) {
        serial_write(" maps-denied="); serial_dec(sandbox->launch.maps_denied,1);
    }
    if(sandbox->launch.throttled) {
        serial_write(" throttled="); serial_dec(sandbox->launch.throttled,1);
    }
#ifdef EIDOLON_RT_DEMAND
    /* Replay R4: instructions answered or ended, by mechanism. */
    static const char *const mechanism_names[]={0," mediated-guard="," mediated-fault="," mediated-step="};
    for(unsigned m=1;m<sizeof(mechanism_names)/sizeof(mechanism_names[0]);m++)
        if(sandbox->launch.mediated[m]) { serial_write(mechanism_names[m]); serial_dec(sandbox->launch.mediated[m],1); }
    if(sandbox->launch.stepped) {
        serial_write(" stepped="); serial_dec(sandbox->launch.stepped,1);
    }
    if(sandbox->launch.step_unsealed) {
        serial_write(" step-unsealed="); serial_dec(sandbox->launch.step_unsealed,1);
    }
    if(sandbox->launch.step_dr6_lost) {
        serial_write(" step-dr6-lost="); serial_dec(sandbox->launch.step_dr6_lost,1);
    }
#endif
    serial_write(" generation="); serial_hex_width(generation,4);
    if(replaying) serial_write(" replay=1");
    else { serial_write(" receipt="); serial_dec(r->serial,1); }
    serial_write("\n");
    KLOG_END();
}
static void launch_receipts_command(void) {
    if(!launch_serial) { serial_write("EIDOLON_LAUNCH_RECEIPTS none\n"); return; }
    const uint64_t first=launch_serial>GU_LAUNCH_RECEIPTS?launch_serial-GU_LAUNCH_RECEIPTS+1:1;
    for(uint64_t n=first;n<=launch_serial;n++) {
        const launch_receipt *r=&launch_receipts[(n-1)%GU_LAUNCH_RECEIPTS];
        serial_write("EIDOLON_LAUNCH_RECEIPT serial="); serial_dec(r->serial,1);
        serial_write(" status="); serial_dec(r->status,1);
        serial_write(" reason="); serial_write(r->reason);
        if(r->maps_denied) {
            serial_write(" maps-denied="); serial_dec(r->maps_denied,1);
        }
        if(r->throttled) {
            serial_write(" throttled="); serial_dec(r->throttled,1);
        }
        serial_write(" generation="); serial_hex_width(r->generation,4);
        if(r->recording) { serial_write(" recording="); serial_dec(r->recording,1); }
        /* Admission is exact. A refusal never becomes a receipt. */
        serial_write(" policy="); serial_dec(r->policy_revision,1);
        serial_write(" requested-ms="); serial_dec(r->time_ms,1);
        serial_write(" admitted-ms="); serial_dec(r->time_ms,1);
        serial_write(" requested-bytes="); serial_dec(r->memory_bytes,1);
        serial_write(" admitted-bytes="); serial_dec(r->memory_bytes,1);
        serial_write("\n");
    }
}
static void launch_usage(void) {
#ifdef EIDOLON_MODEL_LINK
    serial_write("usage: run [--grant LIST] [--time MS] [--memory BYTES] [--model-wait SECONDS] /work/PATH [ARG...]\n");
#else
    serial_write("usage: run [--grant LIST] [--time MS] [--memory BYTES] [--record|--no-record] [--cpu virtual|exact|native] /work/PATH [ARG...]\n");
#endif
#ifdef EIDOLON_AP_EXEC
    serial_write("usage: start --resident [--keep] [--cpu-ms MS] [--grant LIST] [--memory BYTES] /work/PATH [ARG...]\n");
#endif
}
static int launch_release_files(gu_sandbox *sandbox) {
    int ok=1;
    while(sandbox->launch.nfiles) {
        const unsigned i=--sandbox->launch.nfiles;
        if(sandbox->launch.files[i].lease && efs_lease_close(&fs,sandbox->launch.files[i].lease)!=EFS_OK) ok=0;
        sandbox->launch.files[i].lease=0;
        sandbox->launch.files[i].handle=0;
        sandbox->launch.files[i].origin=0;
    }
    return ok;
}
static void launch_caps(launch_state *l) {
    static const uint64_t order[]={GU_CAP_CONSOLE,GU_CAP_INPUT,GU_CAP_CLOCK,GU_CAP_RANDOM,GU_CAP_SPAWN,GU_CAP_THREADS
#ifdef EIDOLON_MODEL_LINK
        ,GU_CAP_MODEL
#endif
#ifdef EIDOLON_CONVERSATION
        ,GU_CAP_CONVERSATION
#endif
    };
    l->ncaps=0;
    for(unsigned i=0;i<sizeof(order)/sizeof(order[0]);i++)
        if(l->granted&order[i]) l->caps[l->ncaps++]=(gu_cap){order[i],0};
#ifdef EIDOLON_HOST_TOOLS
    if(l->tool_kind) l->caps[l->ncaps++]=(gu_cap){GU_CAP_TOOL,l->tool_kind};
#endif
    for(unsigned i=0;i<l->nfiles;i++)
        l->caps[l->ncaps++]=(gu_cap){GU_CAP_FILE_READ,l->files[i].handle};
    if(l->dir.handle) l->caps[l->ncaps++]=(gu_cap){GU_CAP_DIR_READ,l->dir.handle};
    if(l->write.handle) l->caps[l->ncaps++]=(gu_cap){GU_CAP_FILE_WRITE,l->write.handle};
}
