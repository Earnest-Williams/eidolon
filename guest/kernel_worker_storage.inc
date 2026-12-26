#ifdef EIDOLON_GUEST_LUAU
static void package_slice(gu_sandbox *sandbox,unsigned draft,const pkg_ref *ref,unsigned view,const ei_request *q,
                          size_t length,ei_reply *out) {
    if(length>PK_FILE || !q->n || q->n>EI_DATA) {
        sandbox->package_source.view=0; out->rc=ES_PATH; return;
    }
    if(!q->offset) {
        size_t got=0;
        uint64_t total=0;
        sandbox->package_source.view=0;
        out->rc=pkg_read_ref(&fs,draft,ref,length?q->path:0,0,sandbox->package_source.data,
                            sizeof(sandbox->package_source.data),&got,&total);
        if(out->rc) return;
        if(total!=got) { out->rc=ES_FORMAT; return; }
        bytes(sandbox->package_source.leaf,q->path,length+1);
        sandbox->package_source.size=got;
        sandbox->package_source.next=0;
        sandbox->package_source.view=view;
        if(package_verified!=UINT64_MAX) ++package_verified;
    } else if(sandbox->package_source.view!=view || sandbox->package_source.next!=q->offset ||
              !equals(sandbox->package_source.leaf,q->path)) {
        sandbox->package_source.view=0; out->rc=ES_STALE; return;
    } else if(package_continued!=UINT64_MAX) ++package_continued;
    const size_t left=sandbox->package_source.size-sandbox->package_source.next;
    const size_t n=left<q->n?left:q->n;
    bytes(out->bytes,sandbox->package_source.data+sandbox->package_source.next,n);
    out->rc=ES_OK; out->n=(unsigned)n; out->value=sandbox->package_source.size;
    sandbox->package_source.next+=n;
    if(n==left) sandbox->package_source.view=0;
}
#endif
#ifdef EIDOLON_NATIVE_BROKER
#if EIDOLON_NATIVE_BROKER_TEST
static unsigned broker_cut;
#ifdef EIDOLON_NATIVE_BROKER_FS
static unsigned fs_cut, fs_commit_cut, fs_package_cut;
static unsigned fs_cap_cut;
#endif
#endif
static void native_journal(const ei_request *q,ei_reply *r) {
    _Static_assert((int)EI_JOURNAL_DATA==(int)B_DATA && (int)EI_PATH==(int)B_PATH,"journal bounds");
    _Static_assert((int)EJ_OK==(int)B_OK && (int)EJ_ABSENT==(int)B_ABSENT &&
        (int)EJ_STALE==(int)B_STALE && (int)EJ_CONFLICT==(int)B_CONFLICT &&
        (int)EJ_RETRY==(int)B_RETRY && (int)EJ_REFUSED==(int)B_REFUSED &&
        (int)EJ_STORAGE==(int)B_STORAGE && (int)EJ_LIMIT==(int)B_LIMIT &&
        (int)EJ_RESYNC==(int)B_RESYNC,"journal status ABI");
#ifdef EIDOLON_NATIVE_BROKER_FS
    r->rc=EJ_REFUSED; return;
#endif
    if(q->op==EI_JOURNAL_AVAILABLE) { r->value=1; return; }
    b_message req;
    clear(&req,sizeof(req));
    switch(q->op) {
    case EI_JOURNAL_FRESH: req.op=B_FRESH; break;
    case EI_JOURNAL_SCOPE: req.op=B_SCOPE; break;
    case EI_JOURNAL_RESUME:
        if(q->n>B_SCOPE_TEXT) { r->rc=EJ_REFUSED; return; }
        req.op=B_RESUME; req.n=q->n; bytes(req.data,q->bytes,q->n); break;
    case EI_JOURNAL_OPEN: req.op=B_OPEN; bytes(req.path,q->path,sizeof(req.path)); break;
    case EI_JOURNAL_READ: req.op=B_READ; req.handle=q->offset&UINT16_MAX; req.delta=q->offset>>16; break;
    case EI_JOURNAL_APPEND:
        r->rc=EJ_REFUSED;
        if(q->offset==0 || q->offset>UINT16_MAX || !q->n || q->n>B_DATA) return;
        req.op=B_ADD; req.id=q->offset; req.n=q->n;
        /* The handle is serialized explicitly, independent of alignment. */
        req.handle=(unsigned char)q->path[0]|((unsigned)(unsigned char)q->path[1]<<8);
        bytes(req.data,q->bytes,q->n);
#if EIDOLON_NATIVE_BROKER_TEST
        req.fault=broker_cut; broker_cut=0;
#endif
        break;
    case EI_JOURNAL_QUERY: req.op=B_QUERY; req.id=q->offset; break;
    case EI_JOURNAL_CLOSE: req.op=B_CLOSE; req.handle=q->offset; break;
    default: r->rc=EJ_REFUSED; return;
    }
    b_service_request(0,&req);
    r->rc=(int)req.rc; r->value=req.value;
    if(req.rc==B_OK && req.n<=B_DATA &&
       (req.op==B_READ || req.op==B_FRESH || req.op==B_SCOPE || req.op==B_RESUME)) {
        r->n=(unsigned)req.n;
        bytes(r->bytes,req.data,r->n);
    }
}
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
static int cap_request(unsigned op) {
    return (op>=EI_CAP_GRANTED && op<=EI_CAP_SEAL) || (op>=EI_DIR_READ && op<=EI_DIR_SEAL);
}
/* Resolve the private name backwards through the bounded edit log. A
 * rename moves a name, not the underlying bytes. Only create/replace records
 * own payloads, and unchanged bytes are read directly from the snapshot. */
static efs_rc working_copy_lookup(gu_sandbox *sandbox,const char *name,char path[EFS_PATH],
                               const dir_edit **payload,efs_info *info) {
    *payload=0;
    for(unsigned i=sandbox->dir_draft.count;i;i--) {
        const dir_edit *e=&sandbox->dir_draft.edit[i-1];
        if(e->op==EI_DIR_RENAME) {
            if(equals(name,(const char *)e->data)) name=e->name;
            else if(equals(name,e->name)) return EFS_MISSING;
        } else if(equals(name,e->name)) {
            *payload=e;
            *info=(efs_info){.size=e->n,.kind=EFS_FILE};
            return EFS_OK;
        }
    }
    if(!dir_child(sandbox->file_grant.anchor,name,dir_name_length(name),path)) return EFS_PATH_ERROR;
    return efs_snapshot_stat(&fs,sandbox->working_copy_snapshot,path,info);
}
static efs_rc working_copy_edit(gu_sandbox *sandbox,const ei_request *q,const char *child) {
    const dir_edit *payload;
    efs_info info;
    char path[EFS_PATH],dest[EI_PATH];
    efs_rc rc=working_copy_lookup(sandbox,q->path,path,&payload,&info);
    if(q->op==EI_DIR_CREATE) {
        if(rc!=EFS_MISSING) return rc?rc:EFS_EXISTS;
    } else {
        if(rc) return rc;
        if(info.kind!=EFS_FILE) return EFS_KIND;
        if(q->op==EI_DIR_REPLACE) return EFS_OK;
        bytes(dest,q->bytes,q->n); dest[q->n]=0;
        if(equals(q->path,dest)) return EFS_OK;
        rc=working_copy_lookup(sandbox,dest,path,&payload,&info);
        if(rc!=EFS_MISSING) return rc?rc:EFS_EXISTS;
    }
    /* The log never mutates directories. An immutable directory at the
       destination's parent is therefore also a directory in the overlay. */
    size_t n=dir_name_length(child);
    while(n && child[n-1]!='/') --n;
    if(n<=1) return EFS_PATH_ERROR;
    bytes(path,child,n-1); path[n-1]=0;
    rc=efs_snapshot_stat(&fs,sandbox->working_copy_snapshot,path,&info);
    return rc?rc:info.kind!=EFS_DIR?EFS_KIND:EFS_OK;
}
static void working_copy_read(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    const dir_edit *payload;
    efs_info info;
    char path[EFS_PATH];
    a->rc=working_copy_lookup(sandbox,q->path,path,&payload,&info);
    if(a->rc) return;
    if(info.kind!=EFS_FILE) { a->rc=ES_KIND; return; }
    size_t got=0;
    if(!payload) a->rc=efs_snapshot_read(&fs,sandbox->working_copy_snapshot,path,q->offset,a->bytes,q->n,&got);
    else if(q->offset<payload->n) {
        got=payload->n-q->offset;
        if(got>q->n) got=q->n;
        bytes(a->bytes,payload->data+(size_t)q->offset,got);
    }
    if(!a->rc) a->n=(unsigned)got;
}
static void dispatch_directory(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    if(q->op<EI_DIR_READ || q->op>EI_DIR_SEAL) return;
    a->rc=efs_directory_current(&fs,sandbox->file_grant.anchor,&sandbox->file_grant.target);
    if(a->rc) return;
    if(sandbox->working_copy_snapshot) {
        efs_info anchor;
        a->rc=efs_snapshot_stat(&fs,sandbox->working_copy_snapshot,sandbox->file_grant.anchor,&anchor);
        if(a->rc) return;
    }
    a->rc=ES_DENIED;
    if(q->op==EI_DIR_SEAL) {
        if(!sandbox->dir_draft.count || sandbox->dir_draft.sealed) return;
        sandbox->dir_draft.sealed=1; a->rc=ES_OK; return;
    }
    char child[EFS_PATH];
    const size_t len=dir_name_length(q->path);
    if(!dir_child(sandbox->file_grant.anchor,q->path,len,child)) { a->rc=ES_PATH; return; }
    if(q->op==EI_DIR_READ) {
        if(sandbox->working_copy_snapshot) { working_copy_read(sandbox,q,a); return; }
        size_t got=0;
        a->rc=efs_single_file(&fs,0,child);
        if(!a->rc) a->rc=efs_read(&fs,0,child,q->offset,a->bytes,q->n,&got);
        if(!a->rc) a->n=(unsigned)got;
        return;
    }
    if(sandbox->dir_draft.sealed) return;
    if(q->op==EI_DIR_RENAME && (q->n>=EI_PATH ||
       !dir_child(sandbox->file_grant.anchor,(const char *)q->bytes,q->n,child))) {
        a->rc=ES_PATH; return;
    }
    if(sandbox->dir_draft.count==DIR_DRAFT_OPS) { a->rc=ES_LIMIT; return; }
    if(sandbox->working_copy_snapshot) {
        a->rc=working_copy_edit(sandbox,q,child);
        if(a->rc) return;
    }
    if(!sandbox->dir_draft.count) {
        sandbox->dir_draft.target=sandbox->file_grant.target;
        bytes(sandbox->dir_draft.anchor,sandbox->file_grant.anchor,dir_name_length(sandbox->file_grant.anchor)+1);
        nf_dir_seed(sandbox->dir_draft.digest,&sandbox->dir_draft.target,sandbox->dir_draft.anchor,sandbox->working_copy_snapshot!=0);
    }
    dir_edit *e=&sandbox->dir_draft.edit[sandbox->dir_draft.count++];
    e->op=q->op; e->n=q->n;
    bytes(e->name,q->path,len+1); bytes(e->data,q->bytes,q->n);
    nf_dir_digest(sandbox->dir_draft.digest,e->op,e->name,e->data,e->n);
    a->rc=ES_OK;
}
static void dispatch_file_grant(gu_sandbox *sandbox,const ei_request *q,ei_reply *a) {
    a->rc=ES_DENIED;
    if(!sandbox->file_grant.session || sandbox->file_grant.session!=sandbox->owner || q->n>EI_DATA) return;
    if(q->op==EI_CAP_GRANTED) {
        a->rc=ES_OK; a->value=sandbox->file_grant.session; return;
    }
    if(q->capability!=sandbox->file_grant.session) return;
    if(q->op==EI_CAP_CLOSE) {
        sandbox->file_grant.session=0;
        working_copy_close(sandbox);
        clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
        clear(&sandbox->dir_draft,sizeof(sandbox->dir_draft));
        a->rc=ES_OK;
    } else if(sandbox->file_grant.directory) {
        dispatch_directory(sandbox,q,a);
    } else if(q->op==EI_CAP_STAT) {
        efs_info info;
        a->rc=efs_target_stat(&fs,&sandbox->file_grant.target,&info);
        if(!a->rc) {
            a->kind=info.kind; a->value=info.size;
            /* Same encoding as the path stat reply on a timed volume. */
            if(info.timed) {
                for(unsigned i=0;i<8;i++) {
                    a->bytes[i]=(uint8_t)(info.created>>(8*i));
                    a->bytes[8+i]=(uint8_t)(info.modified>>(8*i));
                }
                a->n=16;
            }
        }
    } else if(q->op==EI_CAP_READ) {
        size_t got=0;
        a->rc=efs_target_read(&fs,&sandbox->file_grant.target,q->offset,a->bytes,q->n,&got);
        if(!a->rc) a->n=(unsigned)got;
    } else if(sandbox->file_grant.writable && !sandbox->file_draft.sealed) {
        if(q->op==EI_CAP_SEAL && sandbox->file_draft.op) {
            if(!efs_lineage_current(&fs,sandbox->file_draft.target.lineage)) { a->rc=ES_STALE; return; }
            nf_target_digest(sandbox->file_draft.digest,&sandbox->file_draft.target,sandbox->file_draft.op,
                             sandbox->file_draft.offset,draft_data(sandbox),sandbox->file_draft.n);
            sandbox->file_draft.sealed=1; a->rc=ES_OK;
        } else if((q->op==EI_CAP_WRITE || q->op==EI_CAP_WRITE_AT) && !sandbox->file_draft.op) {
            const uint64_t limit=(uint64_t)UINT32_MAX*4096;
            if(q->op==EI_CAP_WRITE_AT && (!q->n || q->offset>=limit || q->n>limit-q->offset)) {
                a->rc=ES_LIMIT; return;
            }
            efs_info info;
            a->rc=efs_target_stat(&fs,&sandbox->file_grant.target,&info);
            if(a->rc) return;
            if(!nf_target_writable(&fs,&sandbox->file_grant.target)) { a->rc=ES_DENIED; return; }
            sandbox->file_draft.target=sandbox->file_grant.target;
            a->rc=efs_lineage(&fs,sandbox->file_draft.target.lineage,0);
            if(a->rc) return;
            sandbox->file_draft.offset=q->op==EI_CAP_WRITE_AT?q->offset:0;
            bytes(draft_data(sandbox),q->bytes,q->n);
            sandbox->file_draft.n=q->n; sandbox->file_draft.op=q->op;
        }
    }
}
#endif
static void controller_commit(void);
static int worker_draft_pending(gu_sandbox *sandbox) {
    return sandbox->tx.value
#ifdef EIDOLON_NATIVE_BROKER_FS
        || sandbox->file_draft.sealed || sandbox->dir_draft.sealed
#endif
        ;
}
#ifdef EIDOLON_GUEST_NATIVE
/* GU_PUBLISH: the worker asks; the person at the console decides. The worker
   is stopped while the resident owns the console, so it cannot type the
   answer, and input typed before the question is dropped rather than taken
   as one. Approval runs exactly the controller's `commit`, then gives the
   same worker a fresh storage session so the shell carries on. */
static int shell_publish(gu_sandbox *sandbox,const gu_health *health,int *answered) {
    *answered=0;
    worker_line_end(sandbox);
    if(health) return 0;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) { launch_denied(sandbox,"publish","controller"); return 0; }
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(sandbox->file_grant.restricted) {
        serial_write("EIDOLON_PUBLISH_REFUSED capability sessions publish from the controller\n");
        return 0;
    }
#endif
    if(!sandbox->tx.value || !sandbox->sealed) {
        serial_write("EIDOLON_PUBLISH_REFUSED no sealed draft\n");
        return 0;
    }
    /* The answer comes from the line editor even if the program captured
       raw keys; the capture is given back if the draft is kept. */
    const int captured=sandbox->key_captured!=0;
    if(captured) (void)sandbox_capture(sandbox,0);
    while(input_byte()>=0) {}
    serial_write("EIDOLON_PUBLISH_REQUEST the worker asks to publish its sealed draft\n");
    char answer[8];
    const unsigned n=line(answer,sizeof(answer),console_echo,0,"publish? [y/N] ");
    *answered=1;
    const int approved=n<sizeof(answer) && (equals(answer,"y") || equals(answer,"yes"));
    if(!approved) {
        if(captured) (void)sandbox_capture(sandbox,1);
        serial_write("EIDOLON_PUBLISH_DECLINED draft kept\n");
        return 0;
    }
    const uint64_t before=efs_generation(&fs);
    controller_commit();
    const int published=efs_generation(&fs)>before;
    /* A publication or a refused draft ended the session (sandbox_discard()); the
       shell keeps running with a new one. A draft kept after a failure keeps
       its session. */
    if(!sandbox->tx.value && es_grant(&svc,sandbox->owner,"/work",0))
        serial_write("EIDOLON_PUBLISH_SESSION unavailable\n");
    else if(sandbox->tx.value && captured) (void)sandbox_capture(sandbox,1);
    return published;
}
#endif
enum { WORKER_EXIT, WORKER_HEALTHY, WORKER_RESUME, WORKER_THREAD_EXIT,
       WORKER_PENDING, WORKER_SUBMITTED, WORKER_BACKED };
#ifdef EIDOLON_GUEST_LUAU
enum { WORKER_TICKS=90000000, WORKER_CALLS=16384 };
#else
enum { WORKER_TICKS=8000000, WORKER_CALLS=EI_MAX_REQUESTS };
#endif
