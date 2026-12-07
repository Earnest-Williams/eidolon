static void oid_write(const efs_oid *id) {
    for(unsigned i=0;i<sizeof(id->bytes);i++) serial_hex_width(id->bytes[i],2);
}
/* Trusted controller maintenance, fenced like package publication. The
   volume becomes incompatible with readers that predate random IDs. */
static void namespace_enable(void) {
    efs_oid root;
    const char *why=0;
    efs_rc rc=EFS_OK;
    if(worker_draft_pending(&worker_sandbox)) why="worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    else if(!b_service_fs_ready()) why="storage-unavailable";
#endif
    else if(efs_identity(&fs,0,0,"/",&root)==EFS_OK) {
        serial_write("EIDOLON_NAMESPACE_ENABLED already root="); oid_write(&root);
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        return;
    }
    else if((rc=efs_begin(&fs,"/"))!=EFS_OK) why="draft-unavailable";
    else if((rc=efs_namespace_enable(&fs))!=EFS_OK) {
        efs_discard(&fs);
        why=rc==EFS_UNSUPPORTED?"no-entropy-source":"entropy-failed";
    } else if((rc=efs_commit(&fs,0,0))!=EFS_OK) {
        if(fs.editing) efs_discard(&fs);
        why="not-published";
    }
    if(why) {
        serial_write("EIDOLON_NAMESPACE_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    (void)efs_identity(&fs,0,0,"/",&root);
    serial_write("EIDOLON_NAMESPACE_ENABLED mode=random128 root="); oid_write(&root);
    serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
}
/* Trusted controller maintenance, fenced like namespace enable. Older
   builds refuse the volume afterwards. */
static void timestamps_enable(void) {
    const char *why=0;
    efs_rc rc=EFS_OK;
    uint64_t published=0;
    if(worker_draft_pending(&worker_sandbox)) why="worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    else if(!b_service_fs_ready()) why="storage-unavailable";
#endif
    else if(efs_published(&fs,0,&published)==EFS_OK) {
        serial_write("EIDOLON_TIMESTAMPS_ENABLED already generation=");
        serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        return;
    }
    else if((rc=efs_begin(&fs,"/"))!=EFS_OK) why="draft-unavailable";
    else if((rc=efs_times_enable(&fs))!=EFS_OK) {
        efs_discard(&fs);
        why=rc==EFS_UNSUPPORTED?"no-wall-clock":"refused";
    } else if((rc=efs_commit(&fs,0,0))!=EFS_OK) {
        if(fs.editing) efs_discard(&fs);
        why="not-published";
    }
    if(why) {
        serial_write("EIDOLON_TIMESTAMPS_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    (void)efs_published(&fs,0,&published);
    serial_write("EIDOLON_TIMESTAMPS_ENABLED generation="); serial_hex_width(efs_generation(&fs),4);
    serial_write(" published="); serial_utc((int64_t)(published/UINT64_C(1000000000)));
    serial_write("\n");
}
static void stamp_write(const char *label,uint64_t ns) {
    serial_write(label);
    if(ns) serial_utc((int64_t)(ns/UINT64_C(1000000000)));
    else serial_write("unknown");
}
static void list_command(const char *path,unsigned ids) {
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,path,&info);
    if(!rc && info.kind!=EFS_DIR) rc=EFS_KIND;
    serial_write(ids?"ls --ids ":"ls "); serial_write(path);
    if(rc) {
        serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    serial_write("\n");
    size_t n=1;
    while(path[n]) ++n;
    unsigned count=0;
    for(unsigned i=0;;i++) {
        efs_entry_info entry;
        if(!efs_entry(&fs,0,i,&entry)) break;
        if(!prefix(entry.path,path) || (n>1 && entry.path[n]!='/')) continue;
        const char *name=entry.path+n+(n>1);
        const char *end=name;
        while(*end && *end!='/') ++end;
        if(*end || end==name) continue;
        serial_write(entry.kind==EFS_DIR?"directory ":"file ");
        serial_dec(entry.kind==EFS_DIR?0:entry.size,1);
        serial_write(" "); serial_write(name);
        if(ids) {
            efs_oid oid;
            serial_write(" id=");
            /* Only a volume without random identities has none to show;
               any other failure is a refusal, not a missing feature. */
            const efs_rc id_rc=efs_identity(&fs,0,0,entry.path,&oid);
            if(id_rc==EFS_OK) oid_write(&oid);
            else if(id_rc==EFS_UNSUPPORTED) serial_write("unavailable");
            else { serial_write("refused rc="); serial_hex_width((unsigned)id_rc,2); }
        }
        serial_write("\n");
        ++count;
    }
    serial_write("entries="); serial_dec(count,1); serial_write("\n");
}
static int find_name_valid(const char *name) {
    for(unsigned i=0;i<EFS_PATH-1;i++) {
        const unsigned c=(unsigned char)name[i];
        if(!c) return i && !equals(name,".") && !equals(name,"..");
        if(c<33 || c>126 || c=='/' || c=='\\') return 0;
    }
    return 0;
}
static void find_command(const char *name) {
    if(!find_name_valid(name)) {
        serial_write("usage: find NAME (one exact basename)\n");
        return;
    }
    /* Refuse in the same form as ls, with the filesystem's reason. */
    efs_info root;
    efs_rc rc=efs_stat(&fs,0,0,"/",&root);
    if(!rc && !efs_generation(&fs)) rc=EFS_STATE;
    if(rc) {
        serial_write("find "); serial_write(name);
        serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    serial_write("find "); serial_write(name); serial_write("\n");
    unsigned matches=0;
    for(unsigned i=0;;i++) {
        efs_entry_info entry;
        if(!efs_entry(&fs,0,i,&entry)) break;
        const char *leaf=entry.path;
        for(const char *p=entry.path;*p;p++) if(*p=='/') leaf=p+1;
        if(!equals(leaf,name)) continue;
        serial_write(entry.kind==EFS_DIR?"directory ":"file ");
        serial_write(entry.path); serial_write("\n");
        ++matches;
    }
    serial_write("matches="); serial_dec(matches,1); serial_write("\n");
}
static void stat_command(const char *path) {
    efs_info info;
    const efs_rc rc=efs_stat(&fs,0,0,path,&info);
    serial_write("stat "); serial_write(path);
    if(rc) { serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); return; }
    serial_write(info.kind==EFS_DIR?" kind=directory":" kind=file");
    serial_write(" size="); serial_dec(info.size,1);
    if(!info.timed) { serial_write(" times=off\n"); return; }
    if(path[0]=='/' && !path[1]) {
        uint64_t published=0;
        (void)efs_published(&fs,0,&published);
        stamp_write(" published=",published);
    } else {
        stamp_write(" created=",info.created);
        stamp_write(" modified=",info.modified);
    }
    serial_write("\n");
}
/* This is a controller command, not a worker IPC operation. Retain one
   committed file view for both reads; never expose or run its contents. */
static int elf_check_read(void *ctx,uint64_t pos,void *out,size_t n) {
    const uint64_t lease=*(const uint64_t *)ctx;
    size_t got=0;
    return efs_lease_read(&fs,lease,pos,out,n,&got)==EFS_OK && got==n;
}
static void elf_check_command(const char *path) {
    if(!prefix(path,"/work/")) {
        serial_write("EIDOLON_ELF_REFUSED reason=path-outside-work\n");
        return;
    }
    uint64_t lease=0;
    efs_info file;
    const efs_rc rc=efs_lease_open(&fs,path,&lease,&file);
    if(rc) {
        serial_write("EIDOLON_ELF_REFUSED reason=file-unavailable rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
        return;
    }
    gu_static_elf_info result;
    const int oversize=file.size>GU_RT_STATIC_ELF_FILE_MAX;
    const gu_elf_check checked=oversize?GU_ELF_INVALID:
        gu_rt_inspect_static_read(elf_check_read,&lease,(size_t)file.size,&result);
    if(efs_lease_close(&fs,lease)!=EFS_OK || checked==GU_ELF_IO) {
        serial_write("EIDOLON_ELF_REFUSED reason=storage-error\n");
        return;
    }
    if(checked!=GU_ELF_OK) {
        serial_write(oversize?"EIDOLON_ELF_REFUSED reason=file-too-large\n":
                              "EIDOLON_ELF_REFUSED reason=unsupported-layout\n");
        return;
    }
    serial_write("EIDOLON_ELF_LAYOUT entry="); serial_hex(result.entry);
    serial_write(" phdr="); serial_hex(result.phdr);
    serial_write(" loads="); serial_dec(result.load_segments,1);
    serial_write(" pages="); serial_dec(result.mapped_pages,1);
    serial_write(" executed=no\n");
}
