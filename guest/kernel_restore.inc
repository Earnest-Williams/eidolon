#define PUBLISH_SETTING "publish.unasked"
#define PUBLISH_LINE PUBLISH_SETTING "="

static int publish_pattern_valid(const char *p) {
    if(!prefix(p,"/work/")) return 0;
    unsigned start=6;
    for(unsigned i=start;i<EFS_PATH;i++) {
        const unsigned c=(unsigned char)p[i];
        if(c=='*') return i==start && i>=6 && !p[i+1];
        if(!c || c=='/') {
            const unsigned n=i-start;
            if(!n || (p[start]=='.' && (n==1 || (n==2 && p[start+1]=='.')))) return 0;
            if(!c) return 1;
            start=i+1;
        } else if(c<33 || c>126 || c=='\\' || c=='=' || c=='?' || c=='[' || c==']') return 0;
    }
    return 0;
}
static int publish_matches(const char *pattern,const char *path) {
    unsigned i=0;
    while(pattern[i] && pattern[i]==path[i]) ++i;
    if(!pattern[i]) return !path[i];
    if(pattern[i]!='*' || !path[i]) return 0;
    for(;path[i];i++) if(path[i]=='/') return 0;
    return 1;
}
static size_t publish_line_end(const char *text,size_t start,size_t n) {
    while(start<n && text[start]!='\n') ++start;
    return start;
}
static int publish_line_key(const char *text,size_t len) {
    return len>=sizeof(PUBLISH_LINE)-1 && prefix(text,PUBLISH_LINE);
}
static int publish_load_pattern(const char *profile,char out[EFS_PATH]) {
    out[0]=0;
    if(!*profile) return 1;
    settings layer;
    size_t n;
    if(sandbox_settings_read(profile,&layer,&n)) return 0;
    unsigned found=0;
    for(size_t at=0;at<n;) {
        const size_t end=publish_line_end(settings_text,at,n);
        if(publish_line_key(settings_text+at,end-at)) {
            const size_t value=at+sizeof(PUBLISH_LINE)-1;
            if(found++ || end-value>=EFS_PATH) return 0;
            bytes(out,settings_text+value,end-value);
            out[end-value]=0;
            if(!equals(out,"off") && !publish_pattern_valid(out)) return 0;
        }
        at=end<n?end+1:end;
    }
    if(equals(out,"off")) out[0]=0;
    return 1;
}
static void publish_setting_print(const char *name) {
    char value[EFS_PATH];
    const int ok=publish_load_pattern(name,value);
    serial_write("sandbox setting profile="); serial_write(name);
    serial_write(" " PUBLISH_SETTING "=");
    serial_write(ok && *value?value:"off");
    if(!ok) serial_write(" reason=unreadable");
    serial_write("\n");
}
static void publish_setting_change(const char *name,const char *value) {
    if(value && !equals(value,"off") && !publish_pattern_valid(value)) {
        sandbox_settings_refused(name,"invalid-value",EFS_FORMAT); return;
    }
    const char *why=maintenance_fenced();
    if(why) { sandbox_settings_refused(name,why,EFS_OK); return; }
    settings layer;
    size_t got;
    efs_rc rc=sandbox_settings_read(name,&layer,&got);
    if(rc) { sandbox_settings_refused(name,"profile-unreadable",rc); return; }
    size_t n=0;
    for(size_t at=0;at<got;) {
        const size_t end=publish_line_end(settings_text,at,got);
        const size_t next=end<got?end+1:end;
        if(!publish_line_key(settings_text+at,end-at)) {
            bytes(sandbox_kept+n,settings_text+at,next-at);
            n+=next-at;
        }
        at=next;
    }
    if(value && !equals(value,"off")) {
        const size_t len=dir_name_length(value), key=sizeof(PUBLISH_LINE)-1;
        const unsigned separator=n && sandbox_kept[n-1]!='\n';
        if(key+len+1+separator>sizeof(sandbox_kept)-n) {
            sandbox_settings_refused(name,"too-large",EFS_LIMIT); return;
        }
        if(separator) sandbox_kept[n++]='\n';
        bytes(sandbox_kept+n,PUBLISH_LINE,key); n+=key;
        bytes(sandbox_kept+n,value,len); n+=len;
        sandbox_kept[n++]='\n';
    } else if(n==got) {
        publish_setting_print(name); return;
    }
    sandbox_settings_path path;
    sandbox_settings_file(name,path);
    why=system_publish(path,sandbox_kept,n,&rc);
    if(why) { sandbox_settings_refused(name,why,rc); return; }
    serial_write("EIDOLON_SANDBOX_SETTING ");
    publish_setting_print(name);
}
static int publish_check_target(const char *path,const efs_target *target) {
    efs_target current;
    return prefix(path,"/work/") && !efs_single_file(&fs,0,path) &&
           !efs_target_file(&fs,path,&current) && launch_same_target(&current,target) &&
           nf_target_writable(&fs,target);
}
static size_t publish_notice(char out[EFS_PATH+64],const char *path,uint64_t generation) {
    static const char header[]="Published ";
    static const char suffix[]=" as generation ";
    char count[20];
    size_t p=sizeof(header)-1, n=0;
    bytes(out,header,p);
    for(unsigned i=0;path[i];i++) out[p++]=path[i];
    bytes(out+p,suffix,sizeof(suffix)-1); p+=sizeof(suffix)-1;
    do { count[n++]=(char)('0'+generation%10); generation/=10; } while(generation);
    while(n) out[p++]=count[--n];
    return p;
}
static uint64_t publish_request(gu_sandbox *s) {
    if(!s->launch.active || !s->launch.resident_ticks || !s->launch.write.handle ||
       !s->file_draft.op || !s->file_draft.publish_path[0]) return GU_PUBLISH_DENIED;
    if(maintenance_fenced() || fs.editing) return GU_PUBLISH_REFUSED;
    if(s->file_draft.target.minimum_generation!=efs_generation(&fs) ||
       !publish_check_target(s->file_draft.publish_path,&s->file_draft.target)) {
        clear(&s->file_draft,sizeof(s->file_draft));
        return GU_PUBLISH_REFUSED;
    }
    efs_info checkpoint;
    if(efs_stat(&fs,0,0,WORKING_COPY_FILE,&checkpoint)!=EFS_MISSING) return GU_PUBLISH_REFUSED;
    char pattern[EFS_PATH];
    if(s->file_draft.op!=EI_CAP_WRITE || !s->launch.publish_conversation ||
       !publish_load_pattern(s->launch.publish_profile,pattern) || !*pattern ||
       !publish_matches(pattern,s->file_draft.publish_path)) {
        nf_target_digest(s->file_draft.digest,&s->file_draft.target,s->file_draft.op,
                         s->file_draft.offset,draft_data(s),s->file_draft.n);
        s->file_draft.sealed=1;
        bytes(&worker_sandbox.file_draft,&s->file_draft,sizeof(s->file_draft));
        /* The foreground sandbox's bytes live in worker_draft_bytes, not inline. */
        bytes(draft_data(&worker_sandbox),s->file_draft.data,s->file_draft.n);
        clear(&s->file_draft,sizeof(s->file_draft));
        serial_write("EIDOLON_RESIDENT_DRAFT pending path=");
        serial_write(worker_sandbox.file_draft.publish_path); serial_write("\n");
        return GU_PUBLISH_PENDING;
    }
    if(!efs_history_enabled(&fs)) return GU_PUBLISH_REFUSED;
    conversation_log l;
    if(conversation_load(&l) || !conversation_exists(&l,s->launch.publish_conversation)) return GU_PUBLISH_REFUSED;
    const uint64_t next=efs_generation(&fs)+1;
    if(!next) return GU_PUBLISH_REFUSED;
    char message[EFS_PATH+64];
    const size_t n=publish_notice(message,s->file_draft.publish_path,next);
    conversation_record record={.conversation=s->launch.publish_conversation,.utc_ns=conversation_time(),
        .author=GU_CONVERSATION_PUBLICATION,.length=(unsigned)n};
    bytes(record.executable,s->launch.conversation_author,sizeof(record.executable));
    if(!b_service_fs_begin(NATIVE_FS_COMMIT,0)) return GU_PUBLISH_REFUSED;
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=efs_history_actor(&fs,EFS_HISTORY_RESIDENT,s->launch.publish_profile);
    if(!rc) rc=efs_target_replace(&fs,&s->file_draft.target,draft_data(s),s->file_draft.n);
    if(!rc) rc=conversation_stage(&l,&record,message);
    if(!rc) rc=efs_commit(&fs,0,0);
    if(fs.editing) efs_discard(&fs);
    const int acknowledged=b_service_fs_end(NATIVE_FS_COMMIT,0);
    if(!rc || !acknowledged) clear(&s->file_draft,sizeof(s->file_draft));
    if(!acknowledged) {
        serial_write("EIDOLON_RESIDENT_PUBLICATION outcome-unknown; inspect history\n");
        return GU_PUBLISH_UNKNOWN;
    }
    if(rc) {
        serial_write("EIDOLON_RESIDENT_PUBLICATION refused rc=");
        serial_hex_width(rc,2); serial_write("\n");
        return GU_PUBLISH_REFUSED;
    }
    serial_write("EIDOLON_RESIDENT_PUBLICATION generation="); serial_dec(next,1);
    serial_write(" profile="); serial_write(s->launch.publish_profile); serial_write("\n");
    return GU_PUBLISH_DONE;
}
static void restore_history(void) {
    if(!b_service_fs_ready() || !efs_history_enabled(&fs)) {
        serial_write("EIDOLON_HISTORY unavailable\n"); return;
    }
    efs_history latest;
    uint64_t before=efs_history_read(&fs,0,&latest)?latest.predecessor+1:0;
    unsigned count=0;
    for(unsigned row=0;row<=EFS_PIN_COUNT && before;row++) {
        efs_history item;
        if(efs_history_read(&fs,before,&item)) {
            serial_write("EIDOLON_HISTORY generation="); serial_dec(before,1);
            serial_write(" previous="); serial_dec(item.predecessor,1);
            serial_write(" by=");
            if(item.actor==EFS_HISTORY_RESIDENT) { serial_write("resident:"); serial_write(item.name); }
            else serial_write(item.actor==EFS_HISTORY_UNDO?"controller:undo":"controller");
            serial_write(efs_has_pin(&fs,item.predecessor)?" restorable=yes\n":" restorable=no\n");
            ++count;
        }
        uint64_t next=0;
        for(unsigned i=0;i<EFS_PIN_COUNT;i++)
            if(fs.pins[i].gen && fs.pins[i].gen+1<before && fs.pins[i].gen+1>next) next=fs.pins[i].gen+1;
        before=next;
    }
    if(!count) serial_write("EIDOLON_HISTORY none\n");
}
static void restore_undo(const char *arg) {
    uint64_t generation=0;
    const char *why=maintenance_fenced();
    if(why) { serial_write("EIDOLON_UNDO refused "); serial_write(why); serial_write("\n"); return; }
    if(!launch_decimal(arg,dir_name_length(arg),&generation) || !generation) {
        serial_write("usage: undo GEN\n"); return;
    }
    if(!b_service_fs_begin(NATIVE_FS_COMMIT,0)) {
        serial_write("EIDOLON_UNDO refused storage-unavailable\n"); return;
    }
    const efs_rc rc=efs_restore_work(&fs,generation);
    const int acknowledged=b_service_fs_end(NATIVE_FS_COMMIT,0);
    if(!acknowledged) serial_write("EIDOLON_UNDO outcome-unknown; inspect history\n");
    else if(rc) {
        serial_write("EIDOLON_UNDO refused rc="); serial_hex_width(rc,2); serial_write("\n");
    } else {
        serial_write("EIDOLON_UNDO generation="); serial_dec(efs_generation(&fs),1);
        serial_write(" restored-before="); serial_dec(generation,1); serial_write("\n");
    }
}
