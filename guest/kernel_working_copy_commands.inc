#ifdef EIDOLON_NATIVE_BROKER_FS
typedef struct {
    uint64_t id;
    uint8_t lineage[16];
    unsigned qualified;
} native_request;
static int request_hex(unsigned c) {
    if(c>='0' && c<='9') return (int)(c-'0');
    c|=32u;
    return c>='a' && c<='f'?(int)(c-'a'+10):-1;
}
static int request_parse(const char *s,native_request *req) {
    *req=(native_request){0};
    while(*s>='0' && *s<='9') {
        unsigned digit=(unsigned)(*s++-'0');
        if(req->id>(UINT64_C(9007199254740991)-digit)/10) return 0;
        req->id=req->id*10+digit;
    }
    if(!req->id || (*s && *s!='@')) return 0;
    if(!*s) return 1;
    ++s; req->qualified=1;
    for(unsigned i=0;i<16;i++) {
        int hi=request_hex((unsigned char)*s);
        if(hi<0) return 0;
        ++s;
        int lo=request_hex((unsigned char)*s);
        if(lo<0) return 0;
        ++s;
        req->lineage[i]=(uint8_t)((unsigned)hi*16+(unsigned)lo);
    }
    return !*s;
}
static void native_cap_worker(const char *path,unsigned writable) {
    if(worker_draft_pending(&worker_sandbox)) { serial_write("commit or discard the sealed draft first\n"); return; }
    if(!b_service_fs_ready()) { serial_write("file grant storage unavailable\n"); return; }
    uint8_t lineage[16];
    efs_rc rc=efs_lineage(&fs,lineage,0);
    if(!rc) rc=efs_target_file(&fs,path,&worker_sandbox.file_grant.target);
    if(!rc && writable && (!prefix(path,"/work/") || !fs.dev.write || !fs.dev.flush ||
                           !nf_target_writable(&fs,&worker_sandbox.file_grant.target)))
        rc=EFS_DENIED;
    if(rc) {
        serial_write("file grant refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    worker_sandbox.file_grant.restricted=1; worker_sandbox.file_grant.writable=writable;
    worker(0);
    clear(&worker_sandbox.file_grant,sizeof(worker_sandbox.file_grant));
}
static void native_dir_worker(const char *path,unsigned working_copy) {
    if(worker_draft_pending(&worker_sandbox)) { serial_write("commit or discard the sealed draft first\n"); return; }
    if(!b_service_fs_ready()) { serial_write("directory grant storage unavailable\n"); return; }
    uint8_t lineage[16];
    efs_rc rc=efs_lineage(&fs,lineage,0);
    if(!rc && ((!equals(path,"/work") && !prefix(path,"/work/")) ||
               !fs.dev.write || !fs.dev.flush)) rc=EFS_DENIED;
    if(!rc) rc=efs_target_directory(&fs,path,&worker_sandbox.file_grant.target);
    if(!rc && working_copy) rc=efs_snapshot_open(&fs,path,&worker_sandbox.working_copy_snapshot);
    if(rc) {
        serial_write("directory grant refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    bytes(worker_sandbox.file_grant.anchor,path,dir_name_length(path)+1);
    worker_sandbox.file_grant.restricted=1; worker_sandbox.file_grant.directory=1;
    worker(0);
    /* Also cover setup failures before there was a worker to revoke. */
    if(!worker_sandbox.dir_draft.sealed) working_copy_close(&worker_sandbox);
    clear(&worker_sandbox.file_grant,sizeof(worker_sandbox.file_grant));
}
static void serial_utc(int64_t);
static void native_lineage_hex(const uint8_t lineage[16]) {
    for(unsigned i=0;i<16;i++) serial_hex_width(lineage[i],2);
}
static void native_lineage_suffix(const uint8_t lineage[16]) {
    serial_write(" lineage="); native_lineage_hex(lineage); serial_write("\n");
}
static void native_fs_status(const char *s,const native_request *req,uint64_t generation) {
    serial_write(s); serial_write(" id="); serial_hex(req->id);
    serial_write(" generation="); serial_hex_width(generation,4);
    native_lineage_suffix(req->lineage);
}
/* Every operation reply keeps the request's lineage, even if the reply
   comes after a broker replacement or from a surviving older ledger. */
static void native_receipt_status(const char *s,const native_request *req,uint64_t generation,
                                  unsigned rc,uint64_t time) {
    serial_write(s); serial_write(" id="); serial_hex(req->id);
    serial_write(" generation="); serial_hex_width(generation,4);
    serial_write(" state=");
    serial_write(lc_operation_name(nf_receipt_state(rc,efs_lineage_current(&fs,req->lineage))));
    if(rc==NF_RECEIPT_OK) {
        serial_write(" time=");
        if(time) serial_utc((int64_t)(time/UINT64_C(1000000000)));
        else serial_write("unknown");
    }
    native_lineage_suffix(req->lineage);
}
static void native_lineage_command(void) {
    uint8_t lineage[16];
    uint64_t since;
    if(!b_service_fs_ready() || efs_lineage(&fs,lineage,&since)) {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE\n"); return;
    }
    serial_write("EIDOLON_NATIVE_FS_LINEAGE lineage="); native_lineage_hex(lineage);
    serial_write(" since="); serial_hex(since); serial_write("\n");
}
static void native_lineage_stale(const native_request *req) {
    uint8_t current[16];
    serial_write("EIDOLON_NATIVE_FS_LINEAGE_STALE current_lineage=");
    if(efs_lineage(&fs,current,0)) serial_write("unavailable");
    else native_lineage_hex(current);
    serial_write(" id="); serial_hex(req->id);
    serial_write(" state=unknown"); native_lineage_suffix(req->lineage);
}
#if EIDOLON_NATIVE_BROKER_TEST
static int native_directory_prepared_cut(void *unused) {
    (void)unused;
    b_service_fs_fixture_stop();
    serial_write("EIDOLON_NATIVE_FS_FIXTURE broker stopped before directory publication\n");
    return 0;
}
static int native_fs_prepared_cut(void *unused) {
    (void)unused;
    serial_write("EIDOLON_NATIVE_FS_FIXTURE cut before superblock publication\n");
    return 0;
}
#endif
static int native_cap_publish(const native_request *req,efs_prepublished hook) {
#ifdef EIDOLON_RESTORE_POINTS
    if(worker_sandbox.file_draft.publish_path[0] &&
       (worker_sandbox.file_draft.target.minimum_generation!=efs_generation(&fs) ||
        !publish_check_target(worker_sandbox.file_draft.publish_path,&worker_sandbox.file_draft.target)))
        return 0;
#endif
    if(!efs_lineage_current(&fs,worker_sandbox.file_draft.target.lineage) ||
       !nf_target_writable(&fs,&worker_sandbox.file_draft.target) || !fs.dev.write || !fs.dev.flush ||
       efs_begin(&fs,"/")) return 0;
    int rc;
    const unsigned n=worker_sandbox.file_draft.n;
    if(worker_sandbox.file_draft.op==EI_CAP_WRITE && n>(EFS_RAM_PAGES-NF_LEDGER_PAGES)*EFS_BLOCK) {
        /* Resolve the captured identity again. The receipt and stream
           become visible in the same generation or neither does. */
        rc=efs_target_stream_begin(&fs,&worker_sandbox.file_draft.target,n);
        if(!rc) rc=efs_stream_push(&fs,draft_data(&worker_sandbox),n);
        if(!rc) rc=efs_stream_finish(&fs);
    } else rc=worker_sandbox.file_draft.op==EI_CAP_WRITE
        ?efs_target_replace(&fs,&worker_sandbox.file_draft.target,draft_data(&worker_sandbox),worker_sandbox.file_draft.n)
        :efs_target_write(&fs,&worker_sandbox.file_draft.target,worker_sandbox.file_draft.offset,draft_data(&worker_sandbox),worker_sandbox.file_draft.n);
    if(!rc && nf_receipt_stage(&fs,req->lineage,req->id,worker_sandbox.file_draft.digest,gk_wall_ns(&boot_clock))==NF_RECEIPT_OK)
        rc=efs_commit(&fs,hook,0);
    else rc=EFS_STATE;
    efs_discard(&fs);
    return rc==EFS_OK;
}
static efs_rc native_directory_edit(const dir_edit *e) {
    char path[EFS_PATH],dest[EFS_PATH];
    if(!dir_child(worker_sandbox.dir_draft.anchor,e->name,dir_name_length(e->name),path)) return EFS_PATH_ERROR;
    if(e->op==EI_DIR_CREATE) {
        efs_rc rc=efs_create(&fs,path,EFS_FILE);
        return !rc && e->n?efs_replace(&fs,path,e->data,e->n):rc;
    }
    efs_rc rc=efs_single_file(&fs,1,path);
    if(rc) return rc;
    if(e->op==EI_DIR_REPLACE) return efs_replace(&fs,path,e->data,e->n);
    if(e->op!=EI_DIR_RENAME || !dir_child(worker_sandbox.dir_draft.anchor,(const char *)e->data,e->n,dest))
        return EFS_PATH_ERROR;
    return efs_rename(&fs,path,dest);
}
static const char *directory_edit_reason(efs_rc rc) {
    switch(rc) {
    case EFS_MISSING: return "source-or-parent-missing";
    case EFS_EXISTS: return "name-already-exists";
    case EFS_KIND: return "not-a-regular-file";
    case EFS_DENIED: return "denied";
    case EFS_LIMIT: return "filesystem-limit";
    case EFS_PATH_ERROR: return "invalid-name";
    case EFS_IO: return "storage-error";
    default: return "filesystem-refused";
    }
}
static int native_directory_publish(const native_request *req,efs_prepublished hook) {
    /* Refuse an uncommitted draft if intervening publication could change a
       relative binding. Exact receipt lookup precedes this fence. */
    const char *why=0;
    efs_info snapshot;
    if(!fs.dev.write || !fs.dev.flush) why="not-writable";
    else if(efs_directory_current(&fs,worker_sandbox.dir_draft.anchor,&worker_sandbox.dir_draft.target)) why="stale-grant";
    else if(worker_sandbox.working_copy_snapshot && efs_snapshot_stat(&fs,worker_sandbox.working_copy_snapshot,worker_sandbox.dir_draft.anchor,&snapshot))
        why="stale-working-copy";
    else if(efs_generation(&fs)!=worker_sandbox.dir_draft.target.minimum_generation+worker_sandbox.dir_draft.saved)
        why="stale-generation";
    else if(efs_begin(&fs,"/")) why="draft-unavailable";
    if(why) {
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason="); serial_write(why); serial_write("\n");
        return 0;
    }
    for(unsigned i=0;i<worker_sandbox.dir_draft.count;i++) {
        const dir_edit *e=&worker_sandbox.dir_draft.edit[i];
        efs_rc rc=native_directory_edit(e);
        if(!rc) continue;
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED edit="); serial_hex_width(i+1,2);
        serial_write(" operation="); serial_write(e->op==EI_DIR_CREATE?"create":e->op==EI_DIR_REPLACE?"replace":"rename");
        serial_write(" reason="); serial_write(directory_edit_reason(rc)); serial_write(" rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
        return 0;
    }
    /* Consume the checkpoint in the same root as its edits and receipt. */
    if(worker_sandbox.dir_draft.saved && efs_unlink(&fs,WORKING_COPY_FILE)) {
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=checkpoint-unavailable\n");
        return 0;
    }
    const unsigned receipt=nf_receipt_stage(&fs,req->lineage,req->id,worker_sandbox.dir_draft.digest,gk_wall_ns(&boot_clock));
    if(receipt!=NF_RECEIPT_OK) {
        efs_discard(&fs);
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=receipt-unavailable rc=");
        serial_hex_width(receipt,2); serial_write("\n");
        return 0;
    }
    const efs_rc rc=efs_commit(&fs,hook,0);
    /* A capacity refusal is before I/O, unlike an uncertain publication. */
    if(rc==EFS_LIMIT) {
        serial_write("EIDOLON_NATIVE_DIR_DRAFT_REFUSED reason=");
        serial_write(fs.diag.reason==EFS_DIAG_SPACE?"no-data-space":"filesystem-limit");
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    }
    efs_discard(&fs);
    return rc==EFS_OK;
}
/* The readiness probe can remount. Check bare forms only after that
   single probe, and never retry a failed probe in the same command. */
static int native_lineage_required(const native_request *req) {
    if(req->qualified || !efs_lineage_changed(&fs)) return 0;
    uint8_t current[16];
    if(efs_lineage(&fs,current,0)) serial_write("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE\n");
    else {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_REQUIRED");
        native_lineage_suffix(current);
    }
    return 1;
}
static void native_fs_commit_ready(native_request req,int automatic) {
    if(!automatic && native_lineage_required(&req)) return;
    const int directory=worker_sandbox.dir_draft.sealed;
    const int capable=worker_sandbox.file_draft.sealed;
    const uint8_t *cap_lineage=directory?worker_sandbox.dir_draft.target.lineage:capable?worker_sandbox.file_draft.target.lineage:0;
    const int has_draft=cap_lineage || (worker_sandbox.tx.value && worker_sandbox.sealed);
    /* Retire a stale sealed draft before allowing any newer publication. */
    if(has_draft && !(cap_lineage?efs_lineage_current(&fs,cap_lineage):
                             es_transaction_current(&svc,worker_sandbox.owner,worker_sandbox.tx))) {
        if(cap_lineage) bytes(req.lineage,cap_lineage,16);
        else (void)es_transaction_lineage(&svc,worker_sandbox.owner,worker_sandbox.tx,req.lineage);
        sandbox_discard(&worker_sandbox);
        native_lineage_stale(&req); return;
    }
    if(automatic && efs_lineage(&fs,req.lineage,0)) {
        native_fs_status("EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE",&req,0); return;
    }
    const uint8_t *digest=directory?worker_sandbox.dir_draft.digest:capable?worker_sandbox.file_draft.digest:has_draft?worker_sandbox.draft_digest:0;
    uint64_t generation,highest,time;
    unsigned rc=nf_receipt(&fs,req.lineage,req.id,digest,&generation,&highest,&time);
    const int current=efs_lineage_current(&fs,req.lineage);
    if(rc==NF_RECEIPT_OK) {
        native_receipt_status("EIDOLON_NATIVE_FS_RECEIPT",&req,generation,rc,time);
        if(has_draft && current) sandbox_discard(&worker_sandbox);
        return;
    }
    if(rc==NF_RECEIPT_CONFLICT) {
        native_receipt_status("EIDOLON_NATIVE_FS_CONFLICT",&req,0,rc,0); return;
    }
    if(!current) { native_lineage_stale(&req); return; }
    if(rc==NF_RECEIPT_RETIRED) {
        native_fs_status(efs_lineage_changed(&fs)?"EIDOLON_NATIVE_FS_LIMIT":
                         "EIDOLON_NATIVE_FS_RETIRED",&req,0); return;
    }
    if(rc!=NF_RECEIPT_ABSENT || !has_draft || (automatic && highest>=UINT64_C(9007199254740991))) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED no authorized sealed draft or storage unavailable",&req,0);
        return;
    }
    if(!worker_sandbox.dir_draft.saved) {
        /* Do not let another draft take the checkpoint's receipt ID.
           Lookup/replay above stays available without altering the disk. */
        efs_info checkpoint;
        const efs_rc stored=efs_stat(&fs,0,0,WORKING_COPY_FILE,&checkpoint);
        if(stored!=EFS_MISSING) {
            native_fs_status(stored?"EIDOLON_NATIVE_FS_NOT_PUBLISHED checkpoint unavailable":
                                     "EIDOLON_NATIVE_FS_NOT_PUBLISHED saved working copy pending",&req,0);
            return;
        }
    }
    if(automatic) req.id=highest+1;
    unsigned cut=0;
    efs_prepublished hook=0;
#if EIDOLON_NATIVE_BROKER_TEST
    cut=fs_commit_cut; fs_commit_cut=0;
    if(cut==B_BEFORE) { hook=directory?native_directory_prepared_cut:native_fs_prepared_cut; cut=0; }
#endif
    if(!b_service_fs_begin(NATIVE_FS_COMMIT,cut)) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED broker unavailable",&req,0); return;
    }
    int published=directory?native_directory_publish(&req,hook):capable?native_cap_publish(&req,hook):
        nf_receipt_stage(&fs,req.lineage,req.id,digest,gk_wall_ns(&boot_clock))==NF_RECEIPT_OK &&
        !es_publish(&svc,worker_sandbox.owner,worker_sandbox.tx,hook,0);
    int acknowledged=b_service_fs_end(NATIVE_FS_COMMIT,cut);
    sandbox_discard(&worker_sandbox);
    if(!acknowledged || !efs_generation(&fs))
        native_fs_status("EIDOLON_NATIVE_FS_QUERY_REQUIRED",&req,0);
    else if(!published) native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED",&req,0);
    else {
        serial_write("EIDOLON_GUEST_PUBLISHED generation=");
        serial_hex_width(efs_generation(&fs),4);
        serial_write(" id="); serial_hex(req.id); native_lineage_suffix(req.lineage);
    }
}
static void native_fs_commit(native_request req,int automatic) {
    if(!b_service_fs_ready()) {
        native_fs_status("EIDOLON_NATIVE_FS_NOT_PUBLISHED storage unavailable",&req,0); return;
    }
    native_fs_commit_ready(req,automatic);
}
static void native_fs_query(const native_request *req) {
    uint64_t generation,highest,time;
    if(!b_service_fs_ready()) {
        native_receipt_status("EIDOLON_NATIVE_FS_STORAGE",req,0,NF_RECEIPT_STORAGE,0); return;
    }
    if(native_lineage_required(req)) return;
    unsigned rc=nf_receipt(&fs,req->lineage,req->id,0,&generation,&highest,&time);
    const int current=efs_lineage_current(&fs,req->lineage);
    native_receipt_status(rc==NF_RECEIPT_OK?"EIDOLON_NATIVE_FS_RECEIPT":
        rc==NF_RECEIPT_ABSENT?(current?"EIDOLON_NATIVE_FS_ABSENT":"EIDOLON_NATIVE_FS_UNRESOLVED"):
        rc==NF_RECEIPT_RETIRED?(current?"EIDOLON_NATIVE_FS_RETIRED":"EIDOLON_NATIVE_FS_UNRESOLVED"):
        "EIDOLON_NATIVE_FS_STORAGE",
        req,generation,rc,time);
}
static void native_fs_command(const char *cmd) {
    if(equals(cmd,"lineage")) { native_lineage_command(); return; }
    if(equals(cmd,"commit")) { native_fs_commit((native_request){0},1); return; }
    const int commit=prefix(cmd,"commit ");
    native_request req;
    if(!request_parse(cmd+(commit?7:8),&req)) {
        serial_write("EIDOLON_NATIVE_FS_LINEAGE_INVALID\n"); return;
    }
    if(commit) native_fs_commit(req,0);
    else native_fs_query(&req);
}
/* A sealed checkpoint is one controller-owned file. Its compact wire form
 * contains no pointers, native padding, capabilities, or user-supplied path
 * authority beyond the recorded anchor and canonical relative operands. */
enum { WS_HEADER=160, WS_EDIT=8+EI_PATH, WS_HASH=32,
       WS_MAX=WS_HEADER+DIR_DRAFT_OPS*(WS_EDIT+EI_DATA)+WS_HASH };
static uint8_t working_copy_record[WS_MAX];
static void ws_put(uint8_t *p,unsigned n,uint64_t v) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(i*8));
}
static uint64_t ws_get(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static int ws_same(const uint8_t *p,const uint8_t *q,size_t n) {
    for(size_t i=0;i<n;i++) if(p[i]!=q[i]) return 0;
    return 1;
}
static size_t working_copy_encode(uint64_t id) {
    uint8_t *b=working_copy_record;
    const efs_target *t=&worker_sandbox.dir_draft.target;
    clear(b,WS_MAX);
    bytes(b,"EIDWSP01",8);
    ws_put(b+8,8,id); ws_put(b+16,8,t->minimum_generation);
    bytes(b+24,t->volume,16); bytes(b+40,t->lineage,16);
    bytes(b+56,t->root.bytes,16); bytes(b+72,t->object.bytes,16);
    bytes(b+88,worker_sandbox.dir_draft.anchor,dir_name_length(worker_sandbox.dir_draft.anchor)+1);
    /* Anchor occupies 72 bytes: count is implied by the exact size. */
    unsigned pos=WS_HEADER;
    for(unsigned i=0;i<worker_sandbox.dir_draft.count;i++) {
        const dir_edit *e=&worker_sandbox.dir_draft.edit[i];
        ws_put(b+pos,4,e->op==EI_DIR_CREATE?1:e->op==EI_DIR_REPLACE?2:3);
        ws_put(b+pos+4,4,e->n);
        bytes(b+pos+8,e->name,dir_name_length(e->name)+1);
        bytes(b+pos+WS_EDIT,e->data,e->n);
        pos+=WS_EDIT+e->n;
    }
    tw_hash(b,pos,b+pos);
    return pos+WS_HASH;
}
/* Inspect without touching the resident batch. Only publish asks to
 * populate it, after checking there is no other draft to preserve. */
static efs_rc working_copy_load(uint64_t *id,efs_target *t,char anchor[EI_PATH],int stage) {
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,WORKING_COPY_FILE,&info);
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size<WS_HEADER+WS_EDIT+WS_HASH || info.size>WS_MAX)
        return EFS_FORMAT;
    rc=efs_single_file(&fs,0,WORKING_COPY_FILE);
    if(rc) return rc;
    uint8_t *b=working_copy_record;
    size_t got=0;
    rc=efs_read(&fs,0,WORKING_COPY_FILE,0,b,(size_t)info.size,&got);
    if(rc) return rc;
    if(got!=info.size || !ws_same(b,(const uint8_t *)"EIDWSP01",8)) return EFS_FORMAT;
    uint8_t digest[32];
    const unsigned end=(unsigned)got-WS_HASH;
    tw_hash(b,end,digest);
    if(!ws_same(digest,b+end,sizeof(digest))) return EFS_FORMAT;
    const uint64_t base=ws_get(b+16,8);
    *id=ws_get(b+8,8);
    if(!*id || *id>UINT64_C(9007199254740991) || !base || base>=UINT64_MAX-1) return EFS_FORMAT;
    const char *record_anchor=(const char *)b+88;
    size_t len=dir_name_length(record_anchor);
    if(!len || (!equals(record_anchor,"/work") && !prefix(record_anchor,"/work/"))) return EFS_FORMAT;
    bytes(anchor,record_anchor,len+1);
    t->minimum_generation=base;
    bytes(t->volume,b+24,16); bytes(t->lineage,b+40,16);
    bytes(t->root.bytes,b+56,16); bytes(t->object.bytes,b+72,16);
    if(stage) {
        worker_sandbox.dir_draft.target=*t;
        bytes(worker_sandbox.dir_draft.anchor,anchor,len+1);
        nf_dir_seed(worker_sandbox.dir_draft.digest,t,anchor,1);
    }
    unsigned count=0;
    for(unsigned pos=WS_HEADER;pos<end;count++) {
        if(end-pos<WS_EDIT || count==DIR_DRAFT_OPS) return EFS_FORMAT;
        const uint64_t tag=ws_get(b+pos,4), n=ws_get(b+pos+4,4);
        const char *name=(const char *)b+pos+8;
        const char *data=(const char *)b+pos+WS_EDIT;
        char child[EFS_PATH];
        len=dir_name_length(name);
        if(tag<1 || tag>3 || n>EI_DATA || n>end-pos-WS_EDIT ||
           !dir_child(anchor,name,len,child) ||
           (tag==3 && (n>=EI_PATH || !dir_child(anchor,data,(size_t)n,child))))
            return EFS_FORMAT;
        if(stage) {
            dir_edit *e=&worker_sandbox.dir_draft.edit[count];
            e->op=tag==1?EI_DIR_CREATE:tag==2?EI_DIR_REPLACE:EI_DIR_RENAME;
            e->n=(unsigned)n;
            bytes(e->name,name,len+1); bytes(e->data,data,(size_t)n);
            nf_dir_digest(worker_sandbox.dir_draft.digest,e->op,e->name,e->data,e->n);
        }
        pos+=WS_EDIT+(unsigned)n;
    }
    if(stage) {
        worker_sandbox.dir_draft.count=count;
        worker_sandbox.dir_draft.sealed=worker_sandbox.dir_draft.saved=1;
    }
    return EFS_OK;
}
static int working_copy_base_current(const efs_target *t,const char *anchor,unsigned saved) {
    return t->minimum_generation && t->minimum_generation<UINT64_MAX-1 &&
        efs_generation(&fs)==t->minimum_generation+saved &&
        efs_directory_current(&fs,anchor,t)==EFS_OK;
}
static void working_copy_refused(const char *reason,efs_rc rc) {
    serial_write("EIDOLON_WORKING_COPY_REFUSED reason="); serial_write(reason);
    serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
}
#if EIDOLON_NATIVE_BROKER_TEST
static unsigned ws_test_fence, ws_test_flushes, ws_test_park;
static int (*ws_test_flush_real)(void *);
static int ws_test_flush(void *ctx) {
    const int ok=ws_test_flush_real(ctx);
    if(!ok || ++ws_test_flushes!=ws_test_fence) return ok;
    if(ws_test_park) {
        serial_write(ws_test_fence==1?"EIDOLON_WORKING_COPY_FIXTURE parked after prepare fence\n":
                                     "EIDOLON_WORKING_COPY_FIXTURE parked after selection fence\n");
        /* Nothing can reach the next write or controller reply. The
           harness kills the whole VM and boots from the same raw disk. */
        for(;;) __asm__ volatile("cli; hlt":::"memory");
    }
    serial_write(ws_test_fence==1?"EIDOLON_WORKING_COPY_FIXTURE lost prepare fence acknowledgement\n":
                                 "EIDOLON_WORKING_COPY_FIXTURE lost selection fence acknowledgement\n");
    return 0;
}
#endif
static efs_rc working_copy_commit(void) {
#if EIDOLON_NATIVE_BROKER_TEST
    if(ws_test_fence && fs.dev.flush) {
        /* Let the actual NVMe fence finish, then lose its acknowledgement.
           Fence 1 prepares the tree; fence 2 has selected it on disk. */
        ws_test_flush_real=fs.dev.flush;
        ws_test_flushes=0;
        fs.dev.flush=ws_test_flush;
        const efs_rc rc=efs_commit(&fs,0,0);
        fs.dev.flush=ws_test_flush_real;
        ws_test_flush_real=0;
        ws_test_fence=ws_test_park=0;
        return rc;
    }
#endif
    return efs_commit(&fs,0,0);
}
static void working_copy_save(const native_request *req) {
    efs_info info;
    if(!worker_sandbox.working_copy_snapshot || !worker_sandbox.dir_draft.sealed || !working_copy_base_current(&worker_sandbox.dir_draft.target,worker_sandbox.dir_draft.anchor,0) ||
       efs_snapshot_stat(&fs,worker_sandbox.working_copy_snapshot,worker_sandbox.dir_draft.anchor,&info)) {
        working_copy_refused("no-current-sealed-working-copy",EFS_STALE); return;
    }
    if(!efs_lineage_current(&fs,req->lineage)) { native_lineage_stale(req); return; }
    efs_rc rc=efs_stat(&fs,0,0,WORKING_COPY_FILE,&info);
    if(rc!=EFS_MISSING) {
        working_copy_refused(rc?"checkpoint-unavailable":"checkpoint-exists",rc?rc:EFS_EXISTS); return;
    }
    uint64_t gen,highest,time;
    if(nf_receipt(&fs,req->lineage,req->id,worker_sandbox.dir_draft.digest,&gen,&highest,&time)!=NF_RECEIPT_ABSENT) {
        working_copy_refused("operation-id-unavailable",EFS_STATE); return;
    }
    const size_t n=working_copy_encode(req->id);
    const char *why="not-saved";
    rc=efs_begin(&fs,"/");
    if(!rc) {
        rc=efs_create(&fs,"/system",EFS_DIR);
        if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,WORKING_COPY_FILE,EFS_FILE);
        if(!rc) rc=efs_replace(&fs,WORKING_COPY_FILE,working_copy_record,n);
        if(!rc) {
            rc=working_copy_commit();
            if(rc==EFS_LIMIT && fs.diag.reason==EFS_DIAG_SPACE) why="no-data-space";
        }
        efs_discard(&fs);
    }
    clear(working_copy_record,sizeof(working_copy_record));
    if(!rc) {
        sandbox_discard(&worker_sandbox);
        native_fs_status("EIDOLON_WORKING_COPY_SAVED",req,efs_generation(&fs));
    } else if(!efs_generation(&fs)) {
        sandbox_discard(&worker_sandbox); /* save might have reached disk: do not leave a live twin */
        native_fs_status("EIDOLON_WORKING_COPY_SAVE_UNKNOWN use working-copy status",req,0);
    } else working_copy_refused(why,rc);
}
static void working_copy_command(const char *cmd) {
    if(!b_service_fs_ready()) { working_copy_refused("storage-unavailable",EFS_STATE); return; }
    native_request req;
    if(prefix(cmd,"working-copy save ")) {
        if(!request_parse(cmd+18,&req)) { working_copy_refused("invalid-id",EFS_PATH_ERROR); return; }
        if(!native_lineage_required(&req)) working_copy_save(&req);
        return;
    }
    const int status=equals(cmd,"working-copy status");
    if(!status && worker_draft_pending(&worker_sandbox)) { working_copy_refused("other-draft-pending",EFS_STATE); return; }
    if(equals(cmd,"working-copy drop")) {
        /* A damaged record is droppable, but this command is not a
           generic unlink for an unexpected namespace binding. */
        efs_rc rc=efs_single_file(&fs,0,WORKING_COPY_FILE);
        if(rc) {
            working_copy_refused(rc==EFS_KIND?"checkpoint-not-file":
                              rc==EFS_MISSING?"no-saved-working-copy":"checkpoint-unavailable",rc);
            return;
        }
        rc=efs_begin(&fs,"/");
        if(!rc) {
            rc=efs_unlink(&fs,WORKING_COPY_FILE);
            if(!rc) rc=working_copy_commit();
            efs_discard(&fs);
        }
        if(!rc) serial_write("EIDOLON_WORKING_COPY_DROPPED\n");
        else if(!efs_generation(&fs)) serial_write("EIDOLON_WORKING_COPY_DROP_UNKNOWN use working-copy status\n");
        else working_copy_refused("not-dropped",rc);
        return;
    }
    if(!status && (!prefix(cmd,"working-copy publish ") || !request_parse(cmd+21,&req))) {
        working_copy_refused("invalid-command-or-id",EFS_PATH_ERROR); return;
    }
    if(!status && native_lineage_required(&req)) return;
    uint64_t id=0;
    efs_target target={0};
    char anchor[EI_PATH];
    efs_rc rc=working_copy_load(&id,&target,anchor,!status);
    clear(working_copy_record,sizeof(working_copy_record));
    if(rc) working_copy_refused(rc==EFS_MISSING?"no-saved-working-copy":"checkpoint-unreadable",rc);
    else if(status) {
        native_request stored={.id=id};
        bytes(stored.lineage,target.lineage,16);
        native_fs_status(working_copy_base_current(&target,anchor,1)?
                         "EIDOLON_WORKING_COPY_PENDING":"EIDOLON_WORKING_COPY_STALE",
                         &stored,target.minimum_generation+1);
    } else if(req.id!=id || !ws_same(req.lineage,target.lineage,16))
        working_copy_refused("different-operation",EFS_DENIED);
    else if(!working_copy_base_current(&target,anchor,1)) working_copy_refused("stale-base",EFS_STALE);
    else native_fs_commit_ready(req,0);
    if(!status) clear(&worker_sandbox.dir_draft,sizeof(worker_sandbox.dir_draft));
}
#endif
