#define JOB_TABLE_PATH "/system/jobs"
enum { JOB_DIGEST = 32, JOB_CHUNK = 4096 };
typedef struct {
    efs_target target;
    uint64_t size;
    uint8_t digest[JOB_DIGEST];
} job_file;

typedef struct {
    uint64_t id,restarts,memory,cpu_ms,model_wait,grants;
    job_file executable,files[GU_LAUNCH_FILES_MAX];
    efs_target directory;
    char command[GU_LINE_BYTES];
} kept_job;

static struct {
    uint8_t magic[8], digest[JOB_DIGEST];
    uint64_t last_id;
    kept_job jobs[GU_KEPT_JOBS];
} job_table;
static const uint8_t job_magic[8]={'E','I','D','J','O','B','S',1};
static uint8_t job_hash_buffer[JOB_DIGEST+JOB_CHUNK];
static int job_table_ready;
static uint64_t job_table_mount;
static const char *maintenance_fenced(void);
static const char *system_publish(const char *,const void *,size_t,efs_rc *);

static int job_equal(const void *left,const void *right,size_t n) {
    const uint8_t *a=left,*b=right;
    for(size_t i=0;i<n;i++) if(a[i]!=b[i]) return 0;
    return 1;
}

static void job_table_digest(uint8_t digest[JOB_DIGEST]) {
    tw_hash((const uint8_t *)&job_table.last_id,
            sizeof(job_table)-offsetof(__typeof__(job_table),last_id),digest);
}

static const char *job_table_load(void) {
    job_table_ready=0;
    clear(&job_table,sizeof(job_table));
    if(maintenance_fenced() || !efs_generation(&fs) || fs.quarantine || fs.newer_lost)
        return "kept-storage-unavailable";
    job_table_mount=fs.mount_serial;
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,JOB_TABLE_PATH,&info);
    if(rc==EFS_MISSING) {
        bytes(job_table.magic,job_magic,sizeof(job_magic));
        job_table_ready=1;
        return 0;
    }
    if(rc) return "kept-storage-unavailable";
    if(info.kind!=EFS_FILE || info.size!=sizeof(job_table)) return "invalid-job-table";
    size_t got=0;
    if(efs_read(&fs,0,JOB_TABLE_PATH,0,&job_table,sizeof(job_table),&got)) return "kept-storage-unavailable";
    uint8_t digest[JOB_DIGEST];
    job_table_digest(digest);
    if(got!=sizeof(job_table) || !job_equal(job_table.magic,job_magic,sizeof(job_magic)) ||
       !job_equal(job_table.digest,digest,sizeof(digest))) return "invalid-job-table";
    for(unsigned i=0;i<GU_KEPT_JOBS;i++) {
        const kept_job *j=&job_table.jobs[i];
        if(!j->id) continue;
        if(j->id>job_table.last_id || j->restarts==GU_JOB_NOT_KEPT ||
           !j->command[0] || j->command[GU_LINE_BYTES-1]) return "invalid-job-table";
        for(unsigned k=0;k<i;k++) if(job_table.jobs[k].id==j->id) return "invalid-job-table";
        for(unsigned k=0;j->command[k];k++)
            if(unsupported_byte((uint8_t)j->command[k])) return "invalid-job-table";
    }
    job_table_ready=1;
    return 0;
}

static const char *job_table_store(void) {
    if(!job_table_ready || maintenance_fenced() || job_table_mount!=fs.mount_serial || fs.quarantine || fs.newer_lost)
        return "kept-storage-unavailable";
    job_table_digest(job_table.digest);
    efs_rc rc=EFS_OK;
    const char *err=system_publish(JOB_TABLE_PATH,&job_table,sizeof(job_table),&rc);
    if(err && (fs.quarantine || fs.newer_lost)) job_table_ready=0;
    return err?"job-table-not-published":0;
}

/* The broker remounts the volume after an NVMe recovery, which gives it
   a new mount serial. Reload then, as the conversation store does, so a
   recovery does not leave kept jobs unavailable until the next boot. */
static const char *job_table_current(void) {
    if(job_table_ready && job_table_mount==fs.mount_serial) return 0;
    return job_table_load();
}

/* Publish an empty table. This is the way out of an unreadable or
   invalid table, which otherwise refuses every keep and forget. */
static void job_forget_all(void) {
    const uint64_t last=job_table_ready && job_table_mount==fs.mount_serial?job_table.last_id:0;
    unsigned count=0;
    for(unsigned i=0;i<GU_KEPT_JOBS;i++) count+=job_table_ready && job_table.jobs[i].id!=0;
    if(maintenance_fenced() || !efs_generation(&fs) || fs.quarantine || fs.newer_lost) {
        launch_refused("kept-storage-unavailable");
        return;
    }
    clear(&job_table,sizeof(job_table));
    bytes(job_table.magic,job_magic,sizeof(job_magic));
    job_table.last_id=last;
    job_table_mount=fs.mount_serial;
    job_table_ready=1;
    const char *err=job_table_store();
    if(err) {
        job_table_ready=0;
        launch_refused(err);
        return;
    }
    for(unsigned k=0;k<DETACHED_ROOTS;k++) background[k].kept_id=0;
    serial_write("EIDOLON_KEPT_FORGOTTEN all count="); serial_dec(count,1); serial_write("\n");
}

static int job_file_capture(job_file *out,const efs_target *target,uint64_t lease,uint64_t size) {
    out->target=*target;
    out->size=size;
    clear(job_hash_buffer,JOB_DIGEST);
    for(uint64_t at=0;at<size;) {
        const size_t n=size-at>JOB_CHUNK?JOB_CHUNK:(size_t)(size-at);
        size_t got=0;
        if(efs_lease_read(&fs,lease,at,job_hash_buffer+JOB_DIGEST,n,&got) || got!=n) return 0;
        tw_hash(job_hash_buffer,(unsigned)(JOB_DIGEST+n),out->digest);
        bytes(job_hash_buffer,out->digest,JOB_DIGEST);
        at+=n;
    }
    return 1;
}

static int job_same_file(const job_file *a,const job_file *b) {
    return a->size==b->size && launch_same_target(&a->target,&b->target) && job_equal(a->digest,b->digest,JOB_DIGEST);
}

static void job_report(const char *prefix,uint64_t id,const char *label,uint64_t count) {
    serial_write(prefix); serial_dec(id,1);
    serial_write(label); serial_dec(count,1); serial_write("\n");
}

static void job_list(void) {
    const char *why=job_table_current();
    if(why) {
        serial_write("EIDOLON_KEPT_UNAVAILABLE reason="); serial_write(why); serial_write("\n");
        return;
    }
    unsigned count=0;
    for(unsigned i=0;i<GU_KEPT_JOBS;i++) {
        const kept_job *j=&job_table.jobs[i];
        if(!j->id) continue;
        ++count;
        uint64_t live=0;
        for(unsigned k=0;k<DETACHED_ROOTS;k++)
            if(background[k].id && background[k].kept_id==j->id) live=background[k].id;
        serial_write("EIDOLON_KEPT_JOB id="); serial_dec(j->id,1);
        serial_write(" restarts="); serial_dec(j->restarts,1);
        serial_write(" live="); serial_dec(live,1);
        serial_write(" command="); serial_write(j->command); serial_write("\n");
    }
    serial_write("EIDOLON_KEPT_JOBS count="); serial_dec(count,1); serial_write("\n");
}

static void job_forget(const char *arg) {
    if(equals(arg,"all")) { job_forget_all(); return; }
    uint64_t id=0;
    unsigned n=0;
    while(arg[n]) ++n;
    const char *err="unknown-kept-job";
    const char *why=job_table_current();
    if(why) err=why;
    else if(launch_decimal(arg,n,&id) && id)
        for(unsigned i=0;i<GU_KEPT_JOBS;i++) if(job_table.jobs[i].id==id) {
            kept_job old;
            bytes(&old,&job_table.jobs[i],sizeof(old));
            clear(&job_table.jobs[i],sizeof(kept_job));
            err=job_table_store();
            if(err) bytes(&job_table.jobs[i],&old,sizeof(old));
            else {
                for(unsigned k=0;k<DETACHED_ROOTS;k++)
                    if(background[k].kept_id==id) background[k].kept_id=0;
                serial_write("EIDOLON_KEPT_FORGOTTEN id="); serial_dec(id,1); serial_write("\n");
                return;
            }
            break;
        }
    launch_refused(err);
}
