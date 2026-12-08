enum { CONVERSATION_BYTES=65536, CONVERSATION_COUNT=16, CONVERSATION_RECORDS=256,
       CONVERSATION_DIGEST=32, CONVERSATION_HEADER=8+CONVERSATION_DIGEST,
       CONVERSATION_HOST_OPERATOR=3 };
#define CONVERSATION_PATH "/system/conversations-v1"
static const uint8_t conversation_magic[8]={'E','I','D','C','O','N','V',1};
static uint8_t conversation_data[CONVERSATION_BYTES];
typedef struct {
    uint64_t id;
    unsigned name_at, name_length;
} conversation_name;
typedef struct {
    uint64_t conversation;
    uint64_t utc_ns;
    uint8_t executable[16];
    uint32_t author, length;
} conversation_record;
typedef struct {
    conversation_name names[CONVERSATION_COUNT];
    unsigned count, records, size;
} conversation_log;
static conversation_log conversation_cache;
static uint64_t conversation_generation,conversation_mount;
_Static_assert(sizeof(conversation_record)==40 && sizeof(gu_conversation_entry)==40,
               "conversation record layout");
_Static_assert(sizeof(gu_conversation_entry)+GU_CONVERSATION_TEXT_MAX<=EI_DATA,
               "conversation reply fits mailbox");

static int conversation_valid_name(const uint8_t *name,unsigned n) {
    if(!n || n>GU_CONVERSATION_NAME_MAX) return 0;
    for(unsigned i=0;i<n;i++) {
        const unsigned c=name[i];
        if((c>='a' && c<='z') || (c>='0' && c<='9') || (i && (c=='-' || c=='_'))) continue;
        return 0;
    }
    return 1;
}
static int conversation_equal(const uint8_t *a,const uint8_t *b,unsigned n) {
    for(unsigned i=0;i<n;i++) if(a[i]!=b[i]) return 0;
    return 1;
}
static uint64_t conversation_find(const conversation_log *l,const uint8_t *name,unsigned n) {
    for(unsigned i=0;i<l->count;i++)
        if(l->names[i].name_length==n && conversation_equal(conversation_data+l->names[i].name_at,name,n))
            return l->names[i].id;
    return 0;
}
static int conversation_exists(const conversation_log *l,uint64_t id) {
    for(unsigned i=0;i<l->count;i++) if(l->names[i].id==id) return 1;
    return 0;
}
static efs_rc conversation_load(conversation_log *l) {
    clear(l,sizeof(*l));
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(!b_service_fs_ready()) return EFS_STATE;
#endif
    if(!efs_generation(&fs) || fs.quarantine || fs.newer_lost) return EFS_STATE;
    const uint64_t generation=efs_generation(&fs);
    if(generation==conversation_generation && fs.mount_serial==conversation_mount) {
        bytes(l,&conversation_cache,sizeof(*l));
        return EFS_OK;
    }
    conversation_generation=0;
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,CONVERSATION_PATH,&info);
    if(rc==EFS_MISSING) {
        bytes(conversation_data,conversation_magic,sizeof(conversation_magic));
        l->size=CONVERSATION_HEADER;
        goto cache;
    }
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size<CONVERSATION_HEADER || info.size>sizeof(conversation_data))
        return EFS_FORMAT;
    size_t got=0;
    rc=efs_read(&fs,0,CONVERSATION_PATH,0,conversation_data,(size_t)info.size,&got);
    if(rc) return rc;
    if(got!=info.size || !conversation_equal(conversation_data,conversation_magic,sizeof(conversation_magic)))
        return EFS_FORMAT;
    uint8_t digest[CONVERSATION_DIGEST];
    tw_hash(conversation_data+CONVERSATION_HEADER,(unsigned)got-CONVERSATION_HEADER,digest);
    if(!conversation_equal(conversation_data+sizeof(conversation_magic),digest,sizeof(digest))) return EFS_FORMAT;
    for(unsigned at=CONVERSATION_HEADER;at<got;) {
        conversation_record r;
        if(got-at<sizeof(r) || l->records==CONVERSATION_RECORDS) return EFS_FORMAT;
        bytes(&r,conversation_data+at,sizeof(r));
        at+=sizeof(r);
        if(!r.length || r.length>got-at) return EFS_FORMAT;
        const uint64_t sequence=++l->records;
        uint8_t zero[16]={0};
        if(!r.author) {
            if(r.conversation!=sequence || r.utc_ns || !conversation_equal(r.executable,zero,16) ||
               l->count==CONVERSATION_COUNT || !conversation_valid_name(conversation_data+at,r.length) ||
               conversation_find(l,conversation_data+at,r.length)) return EFS_FORMAT;
            l->names[l->count++]=(conversation_name){sequence,at,r.length};
        } else if((r.author!=GU_CONVERSATION_AGENT && r.author!=GU_CONVERSATION_OPERATOR && r.author!=GU_CONVERSATION_PUBLICATION &&
                   r.author!=CONVERSATION_HOST_OPERATOR) ||
                  (r.author!=GU_CONVERSATION_AGENT && r.author!=GU_CONVERSATION_PUBLICATION)!=conversation_equal(r.executable,zero,16) ||
                  r.length>GU_CONVERSATION_TEXT_MAX || !conversation_exists(l,r.conversation)) {
            return EFS_FORMAT;
        }
        at+=r.length;
    }
    l->size=(unsigned)got;
cache:
    conversation_generation=generation;
    conversation_mount=fs.mount_serial;
    bytes(&conversation_cache,l,sizeof(*l));
    return EFS_OK;
}
static efs_rc conversation_stage(const conversation_log *l,const conversation_record *r,const void *payload) {
    if(l->records==CONVERSATION_RECORDS || sizeof(*r)+r->length>sizeof(conversation_data)-l->size)
        return EFS_LIMIT;
    conversation_generation=0;
    unsigned n=l->size;
    bytes(conversation_data+n,r,sizeof(*r)); n+=sizeof(*r);
    bytes(conversation_data+n,payload,r->length); n+=r->length;
    tw_hash(conversation_data+CONVERSATION_HEADER,n-CONVERSATION_HEADER,
            conversation_data+sizeof(conversation_magic));
    efs_rc rc=efs_create(&fs,"/system",EFS_DIR);
    if(!rc || rc==EFS_EXISTS) rc=efs_create(&fs,CONVERSATION_PATH,EFS_FILE);
    if(!rc || rc==EFS_EXISTS) rc=efs_replace(&fs,CONVERSATION_PATH,conversation_data,n);
    return rc;
}
static efs_rc conversation_save(const conversation_log *l,const conversation_record *r,const void *payload) {
    if(fs.editing || worker_draft_pending(&worker_sandbox)) return EFS_STATE;
    efs_rc rc=efs_begin(&fs,"/");
    if(!rc) rc=conversation_stage(l,r,payload);
    if(!rc) rc=efs_commit(&fs,0,0);
    if(fs.editing) efs_discard(&fs);
    return rc;
}
static uint64_t conversation_time(void) {
    int64_t secs;
    uint32_t nanos;
    if(!clk_wall(&boot_clock,&secs,&nanos) || secs<0 ||
       (uint64_t)secs>(UINT64_MAX-nanos)/UINT64_C(1000000000)) return 0;
    return (uint64_t)secs*UINT64_C(1000000000)+nanos;
}
static uint64_t conversation_read(const conversation_log *l,uint64_t id,uint64_t after,gu_mail *m) {
    if(!conversation_exists(l,id) || after>l->records) return GU_CONVERSATION_ERROR;
    unsigned sequence=0;
    for(unsigned at=CONVERSATION_HEADER;at<l->size;) {
        conversation_record r;
        bytes(&r,conversation_data+at,sizeof(r)); at+=sizeof(r);
        ++sequence;
        if(r.author && r.conversation==id && sequence>after) {
            gu_conversation_entry e={.sequence=sequence,.utc_ns=r.utc_ns,.author=r.author==CONVERSATION_HOST_OPERATOR?GU_CONVERSATION_OPERATOR:r.author,.length=r.length};
            bytes(e.executable,r.executable,sizeof(e.executable));
            bytes(m->q.bytes,&e,sizeof(e));
            bytes(m->q.bytes+sizeof(e),conversation_data+at,r.length);
            m->q.n=(uint32_t)(sizeof(e)+r.length);
            return sequence;
        }
        at+=r.length;
    }
    return 0;
}
static uint64_t conversation_call(gu_sandbox *sandbox,uint64_t op,uint64_t id,uint64_t after,gu_mail *m) {
    const uint32_t n=m->q.n;
    m->q.n=0;
    conversation_log l;
    if(conversation_load(&l)) return GU_CONVERSATION_ERROR;
    if(op==GU_CONVERSATION_OPEN) {
        if(!conversation_valid_name(m->q.bytes,n)) return GU_CONVERSATION_ERROR;
        const uint64_t existing=conversation_find(&l,m->q.bytes,n);
        if(existing) return existing;
        if(l.count==CONVERSATION_COUNT) return GU_CONVERSATION_ERROR;
        const conversation_record r={.conversation=l.records+1,.length=n};
        return conversation_save(&l,&r,m->q.bytes)?GU_CONVERSATION_ERROR:r.conversation;
    }
    if(op==GU_CONVERSATION_READ) return conversation_read(&l,id,after,m);
    if(!n || n>GU_CONVERSATION_TEXT_MAX || !conversation_exists(&l,id)) return GU_CONVERSATION_ERROR;
    conversation_record r={.conversation=id,.utc_ns=conversation_time(),.author=GU_CONVERSATION_AGENT,.length=n};
    bytes(r.executable,sandbox->launch.conversation_author,sizeof(r.executable));
    return conversation_save(&l,&r,m->q.bytes)?GU_CONVERSATION_ERROR:l.records+1;
}
