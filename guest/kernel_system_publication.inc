/* Controller maintenance: why storage cannot take a change now, or 0. */
static const char *maintenance_fenced(void) {
    if(worker_draft_pending(&worker_sandbox)) return "worker-draft-pending";
#ifdef EIDOLON_NATIVE_BROKER_FS
    if(!b_service_fs_ready()) return "storage-unavailable";
#endif
    return 0;
}
/* Replace one resident file under /system as its own publication. */
static const char *system_publish(const char *path,const void *data,size_t n,efs_rc *rc) {
    if((*rc=efs_begin(&fs,"/"))!=EFS_OK) return "draft-unavailable";
    *rc=efs_create(&fs,"/system",EFS_DIR);
    if(!*rc || *rc==EFS_EXISTS) *rc=efs_create(&fs,path,EFS_FILE);
    if(!*rc || *rc==EFS_EXISTS) *rc=efs_replace(&fs,path,data,n);
    if(!*rc) *rc=efs_commit(&fs,0,0);
    if(fs.editing) efs_discard(&fs);
    return *rc?"not-published":0;
}
#ifdef EIDOLON_BUILD_HANDOFF
#include "build_handoff.inc"
#endif
