#ifdef EIDOLON_LAUNCH_RESIDENT
#if EIDOLON_LAUNCH_TEST
/* launch_payload_quiet: reads by the recorder and replay, not the loader,
   which the segment-read fixture must not count. */
static unsigned launch_fixture_payload_fail,launch_payload_reads,launch_payload_quiet;
#endif
_Static_assert(GU_LAUNCH_CAPS_MAX>=6+GU_LAUNCH_FILES_MAX+GU_LAUNCH_DIRS_MAX+GU_LAUNCH_WRITES_MAX,
               "capability table fits every grant");
_Static_assert(GU_DIR_NAME_MAX<=EFS_PATH,"listing entry bounds");
_Static_assert(GU_LAUNCH_MEMORY_MAX==GU_RT_WINDOW_END-GU_ANON_LOW,"launch memory cap is what a program can map");
_Static_assert(EIDOLON_IMAGE_CEILING<=GU_RT_WINDOW_BASE,"the seed keeps the kernel image below the program range");
typedef struct {
    uint64_t serial, maps_denied, recording, throttled;
    uint64_t policy_revision, time_ms, memory_bytes;
    unsigned status, generation;
    const char *reason;
} launch_receipt;
static launch_receipt launch_receipts[GU_LAUNCH_RECEIPTS];
static uint64_t launch_serial;
#ifdef EIDOLON_MODEL_LINK
#include "model_link.inc"
_Static_assert(GU_LAUNCH_CAPS_MAX>=7+GU_LAUNCH_FILES_MAX+GU_LAUNCH_DIRS_MAX+GU_LAUNCH_WRITES_MAX,
               "capability table fits the model grant");
#endif
static int launch_allowed(gu_sandbox *sandbox,uint64_t kind) {
    return !sandbox->launch.active || (sandbox->launch.granted&kind)!=0;
}
#define LAUNCH_ALLOWED(sandbox,kind) launch_allowed(sandbox,kind)
static void launch_denied(gu_sandbox *sandbox,const char *what,const char *capability) {
    worker_line_end(sandbox);
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_LAUNCH_DENIED op="); serial_write(what);
    serial_write(" capability="); serial_write(capability); serial_write("\n");
    KLOG_END();
}
#ifdef EIDOLON_BUILD_HANDOFF
enum { HANDOFF_BUILD=1, HANDOFF_TRIAL=2 };
static uint64_t handoff_trial_read(uint64_t,uint64_t,uint64_t,gu_mail *);
static uint64_t handoff_trial_write(uint64_t,uint64_t,uint64_t,gu_mail *);
static uint64_t handoff_stage(uint64_t,uint64_t,uint64_t,uint64_t,const gu_mail *);
#endif
static uint64_t launch_read(gu_sandbox *sandbox,uint64_t handle,uint64_t offset,uint64_t n,gu_mail *m) {
    if(!handle || !n || n>EI_DATA) return 0;
#ifdef EIDOLON_BUILD_HANDOFF
    if(sandbox->launch.handoff_mode==HANDOFF_TRIAL)
        return (sandbox->launch.granted&GU_CAP_FILE_READ)?handoff_trial_read(handle,offset,n,m):0;
#endif
    for(unsigned i=0;i<sandbox->launch.nfiles;i++) {
        if(sandbox->launch.files[i].handle!=handle) continue;
        size_t got=0;
        if(efs_lease_read(&fs,sandbox->launch.files[i].lease,offset,m->q.bytes,(size_t)n,&got)!=EFS_OK) return 0;
        /* Success and length are separate, so a read at the end of the
           file (0 bytes) is not mistaken for a refusal. */
        m->q.n=(unsigned)got;
        return 1;
    }
    launch_denied(sandbox,"read","file");
    return 0;
}
/* A read-only directory grant names a directory by its stable identity and
   binding, resolved once at launch. Every use rechecks both, so a replaced
   or moved directory ends the grant's reach instead of following the name.
   Listing reads the current committed generation; a file opened through
   the grant is pinned (leased) when it is opened. A path operand is
   relative and canonical: no "." or "..", no empty component. */
#if EIDOLON_LAUNCH_TEST
static unsigned launch_fixture_dir_replace,launch_fixture_dir_move;
static void launch_fixture_publish(const char *done,efs_rc rc) {
    serial_write("EIDOLON_LAUNCH_FIXTURE ");
    serial_write(done);
    serial_write(rc?"-refused\n":"\n");
}
static void launch_replace_opened(const char *path) {
    static const char newer[]="replaced after open\n";
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=efs_replace(&fs,path,newer,sizeof(newer)-1);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    launch_fixture_publish("dir-replaced",rc);
}
static void launch_dir_move(const char *anchor) {
    static const char suffix[]="-moved";
    char moved[EFS_PATH];
    const size_t n=dir_name_length(anchor);
    efs_rc rc=EFS_PATH_ERROR;
    if(n && n+sizeof(suffix)<=EFS_PATH) {
        bytes(moved,anchor,n);
        bytes(moved+n,suffix,sizeof(suffix));
        rc=efs_begin(&fs,"/");
        if(!rc) rc=efs_rename(&fs,anchor,moved);
        if(!rc) rc=efs_commit(&fs,0,0);
        efs_discard(&fs);
    }
    launch_fixture_publish("dir-moved",rc);
}
#endif
static int launch_dir_path(gu_sandbox *sandbox,uint64_t handle,const gu_mail *m,
                           char out[EFS_PATH],int whole) {
    launch_state *l=&sandbox->launch;
    if(!handle || handle!=l->dir.handle) { launch_denied(sandbox,"dir","directory"); return 0; }
    if(efs_directory_current(&fs,l->dir.anchor,&l->dir.target)!=EFS_OK) {
        launch_denied(sandbox,"dir","stale-directory");
        return 0;
    }
    const unsigned n=m->q.n;
    if(!n && whole) {
        bytes(out,l->dir.anchor,dir_name_length(l->dir.anchor)+1);
        return 1;
    }
    if(n>EI_DATA || !dir_child(l->dir.anchor,(const char *)m->q.bytes,n,out)) {
        launch_denied(sandbox,"dir","path");
        return 0;
    }
    return 1;
}
static uint64_t launch_dir_entry(gu_sandbox *sandbox,uint64_t handle,uint64_t index,gu_mail *m) {
    char base[EFS_PATH];
#if EIDOLON_LAUNCH_TEST
    /* Fires on a listing, so a file opened earlier can be read after. */
    if(launch_fixture_dir_move && handle && handle==sandbox->launch.dir.handle) {
        launch_fixture_dir_move=0;
        worker_line_end(sandbox);
        launch_dir_move(sandbox->launch.dir.anchor);
    }
#endif
    if(!launch_dir_path(sandbox,handle,m,base,1)) return 0;
    const size_t bn=dir_name_length(base);
    efs_entry_info e;
    /* Bindings are kept in path order, so a generation lists the same
       entries in the same order every time. */
    for(unsigned i=0;efs_entry(&fs,0,i,&e);i++) {
        size_t n=0;
        while(n<EFS_PATH && e.path[n]) ++n;
        if(n==EFS_PATH || n<=bn+1 || e.path[bn]!='/') continue;
        int direct=1;
        for(size_t j=0;direct && j<bn;j++) direct=e.path[j]==base[j];
        for(size_t j=bn+1;direct && j<n;j++) direct=e.path[j]!='/';
        /* A name longer than a listing entry holds is one a program could
           not name back either (its paths are at most EI_PATH bytes), so
           it is not listed. */
        if(!direct || n-bn-1>GU_DIR_NAME_MAX) continue;
        if(index) { --index; continue; }
        gu_dir_entry out;
        clear(&out,sizeof(out));
        out.generation=efs_generation(&fs);
        out.kind=e.kind==EFS_DIR?GU_DIR_DIRECTORY:GU_DIR_FILE;
        out.size=out.kind==GU_DIR_FILE?e.size:0;
        out.name_length=(uint32_t)(n-bn-1);
        bytes(out.name,e.path+bn+1,out.name_length);
        bytes(m->q.bytes,&out,sizeof(out));
        m->q.n=sizeof(out);
        return 1;
    }
    return 0;
}
static uint64_t launch_dir_open(gu_sandbox *sandbox,uint64_t handle,gu_mail *m) {
    launch_state *l=&sandbox->launch;
    char path[EFS_PATH];
    if(!launch_dir_path(sandbox,handle,m,path,0)) return 0;
    unsigned held=0, slot=l->nfiles;
    for(unsigned i=0;i<l->nfiles;i++) {
        if(l->files[i].origin) ++held;
        if(slot==l->nfiles && !l->files[i].handle && !l->files[i].lease) slot=i;
    }
    if(held>=GU_LAUNCH_OPEN_MAX || l->next_handle==UINT64_MAX ||
       (slot==l->nfiles && l->nfiles==GU_LAUNCH_FILES_MAX+GU_LAUNCH_OPEN_MAX)) {
        launch_denied(sandbox,"dir-open","open-limit");
        return 0;
    }
    /* A scoped client never follows a second binding: an alias could name
       the same object from outside the grant. */
    uint64_t lease=0;
    efs_info info;
    if(efs_single_file(&fs,0,path)!=EFS_OK || efs_lease_open(&fs,path,&lease,&info)!=EFS_OK) {
        launch_denied(sandbox,"dir-open","file");
        return 0;
    }
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_dir_replace) {
        launch_fixture_dir_replace=0;
        worker_line_end(sandbox);
        launch_replace_opened(path);
    }
#endif
    l->files[slot].lease=lease;
    l->files[slot].handle=++l->next_handle;
    l->files[slot].origin=handle;
    if(slot==l->nfiles) ++l->nfiles;
    return l->files[slot].handle;
}
static uint64_t launch_close(gu_sandbox *sandbox,uint64_t handle) {
    launch_state *l=&sandbox->launch;
#ifdef EIDOLON_BUILD_HANDOFF
    if(l->handoff_mode==HANDOFF_TRIAL) {
        if(!(l->granted&GU_CAP_FILE_READ) || handle!=l->caps[0].handle) return 0;
        l->granted&=~(uint64_t)GU_CAP_FILE_READ;
        return 1;
    }
#endif
    for(unsigned i=0;handle && i<l->nfiles;i++) {
        if(l->files[i].handle!=handle) continue;
        const uint64_t lease=l->files[i].lease;
        l->files[i].handle=l->files[i].lease=l->files[i].origin=0;
        if(lease) (void)efs_lease_close(&fs,lease);
        return 1;
    }
    launch_denied(sandbox,"close","file");
    return 0;
}
static void serial_dec(uint64_t,unsigned);
/* A write grant names one file by identity. The program never publishes:
   it stages one proposed edit in the sandbox's draft, the same draft a Luau
   capability session uses, and only the controller commits it. */
static uint64_t launch_write(gu_sandbox *sandbox,uint64_t handle,uint64_t offset,uint64_t mode,gu_mail *m) {
#ifdef EIDOLON_BUILD_HANDOFF
    if(sandbox->launch.handoff_mode==HANDOFF_TRIAL)
        return handoff_trial_write(handle,offset,mode,m);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    launch_state *l=&sandbox->launch;
    if(!handle || handle!=l->write.handle) { launch_denied(sandbox,"write","file"); return 0; }
    const unsigned n=m->q.n;
    const uint64_t limit=(uint64_t)UINT32_MAX*4096;
    if(mode==GU_WRITE_APPEND && sandbox->file_draft.op==EI_CAP_WRITE && !sandbox->file_draft.sealed) {
        /* Append to the staged replacement (U5): the file's new contents
           grow by the mailbox's bytes, up to the draft's capacity. */
        const unsigned capacity=draft_capacity(sandbox);
        if(n>EI_DATA || n>capacity || sandbox->file_draft.n>capacity-n) {
            launch_denied(sandbox,"write","bounds");
            return 0;
        }
        bytes(draft_data(sandbox)+sandbox->file_draft.n,m->q.bytes,n);
        sandbox->file_draft.n+=n;
        return 1;
    }
    /* An append with nothing staged starts the replacement. */
    if(mode==GU_WRITE_APPEND) mode=GU_WRITE_REPLACE;
    if(n>EI_DATA || (mode!=GU_WRITE_REPLACE && mode!=GU_WRITE_AT) ||
       (mode==GU_WRITE_AT && (!n || offset>=limit || n>limit-offset))) {
        launch_denied(sandbox,"write","bounds");
        return 0;
    }
    efs_info info;
    if(efs_target_stat(&fs,&l->write.target,&info)!=EFS_OK || !nf_target_writable(&fs,&l->write.target)) {
        launch_denied(sandbox,"write","stale-file");
        return 0;
    }
    clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
    sandbox->file_draft.target=l->write.target;
#ifdef EIDOLON_RESTORE_POINTS
    if(l->resident_ticks) {
        if(!publish_check_target(l->publish_path,&l->write.target)) {
            clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
            launch_denied(sandbox,"write","stale-binding");
            return 0;
        }
        sandbox->file_draft.target.minimum_generation=efs_generation(&fs);
        bytes(sandbox->file_draft.publish_path,l->publish_path,sizeof(l->publish_path));
    }
#endif
    if(efs_lineage(&fs,sandbox->file_draft.target.lineage,0)!=EFS_OK) {
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        launch_denied(sandbox,"write","lineage");
        return 0;
    }
    sandbox->file_draft.op=mode==GU_WRITE_AT?EI_CAP_WRITE_AT:EI_CAP_WRITE;
    sandbox->file_draft.offset=mode==GU_WRITE_AT?offset:0;
    bytes(draft_data(sandbox),m->q.bytes,n);
    sandbox->file_draft.n=n;
    return 1;
#else
    (void)handle; (void)offset; (void)mode; (void)m;
    launch_denied(sandbox,"write","file");
    return 0;
#endif
}
/* At a normal exit a staged edit is sealed for the controller. Any other
   end goes through fault(), which discards the draft. */
static void launch_seal_write(gu_sandbox *sandbox) {
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(!sandbox->launch.write.handle || !sandbox->file_draft.op || sandbox->file_draft.sealed) return;
#ifdef EIDOLON_RESTORE_POINTS
    if(sandbox->launch.resident_ticks) {
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        return;
    }
#endif
    worker_line_end(sandbox);
    KLOG_BEGIN(LOG_STORAGE,LOG_INFO);
    if(!efs_lineage_current(&fs,sandbox->file_draft.target.lineage)) {
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        serial_write("EIDOLON_LAUNCH_DRAFT_DISCARDED reason=lineage\n");
    } else {
        nf_target_digest(sandbox->file_draft.digest,&sandbox->file_draft.target,sandbox->file_draft.op,
                         sandbox->file_draft.offset,draft_data(sandbox),sandbox->file_draft.n);
        sandbox->file_draft.sealed=1;
        serial_write("EIDOLON_LAUNCH_DRAFT op=");
        serial_write(sandbox->file_draft.op==EI_CAP_WRITE?"replace":"write-at");
        serial_write(" bytes="); serial_dec(sandbox->file_draft.n,1);
        serial_write("\n");
    }
    KLOG_END();
#else
    (void)sandbox;
#endif
}
static int launch_storage_session(gu_sandbox *sandbox) { return !sandbox->launch.active; }
static int elf_check_read(void *,uint64_t,void *,size_t);
static int launch_payload_reader(void *ctx,uint64_t offset,void *out,size_t n) {
#if EIDOLON_LAUNCH_TEST
    if(launch_fixture_payload_fail && !launch_payload_quiet && ++launch_payload_reads==3) {
        launch_fixture_payload_fail=0;
        return 0;
    }
#endif
    return elf_check_read(ctx,offset,out,n);
}
#else
#define LAUNCH_ALLOWED(sandbox,kind) 1
#define launch_storage_session(sandbox) 1
#endif
#ifdef EIDOLON_GUEST_LUAU
static int resident_prepare(gu_sandbox *sandbox,gu_image_start *image) {
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) {
        const launch_state *l=&sandbox->launch;
#ifdef EIDOLON_RT_DEMAND
        sandbox->address_space.mediation=l->cpu_mode;
#endif
        return gu_rt_prepare_read(&sandbox->address_space,l->read,l->ctx,l->size,image,
                                  l->frame_parent,(unsigned)(l->memory_bytes/PAGE),0);
    }
#endif
#if defined(EIDOLON_RT_DEMAND)
    return gu_rt_prepare(&sandbox->address_space,gu_blob_start,(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start,image);
#else
    (void)sandbox;
    return gu_rt_prepare(gu_blob_start,(uintptr_t)gu_blob_end-(uintptr_t)gu_blob_start,
                         low[1],pages,user_stack,image)?GU_PREPARE_OK:GU_PREPARE_PLAN;
#endif
}
#ifdef EIDOLON_LAUNCH_RESIDENT
static void replay_startup(const gu_sandbox *,uint64_t *,uint64_t *);
static uint64_t resident_startup(gu_sandbox *sandbox,gu_image_start *image) {
    uint64_t time_ms=sandbox->launch.time_ms, memory=sandbox->launch.memory_bytes;
    replay_startup(sandbox,&time_ms,&memory);
    const gu_startup_spec spec={sandbox->launch.args,sandbox->launch.argc,time_ms,memory,
                                sandbox->launch.caps,sandbox->launch.ncaps};
    return gu_rt_startup(SPACE_ARGS(sandbox) &spec,image);
}
#endif
#endif /* EIDOLON_GUEST_LUAU */
