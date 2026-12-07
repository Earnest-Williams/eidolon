/* Persisted log: newest whole lines, bounded. A save appends entries not
   yet saved this boot; the controller fences it like other maintenance. */
enum { LOG_SAVE_BYTES=64*1024, LOG_SHOW=20 };
#define LOG_PATH "/system/log"
static char log_old[LOG_SAVE_BYTES], log_new[LOG_SAVE_BYTES];
static uint64_t log_saved_through;
static unsigned log_count(const char *s,unsigned fallback) {
    if(!*s) return fallback;
    unsigned n=0;
    while(*s>='0' && *s<='9' && n<100000) n=n*10+(unsigned)(*s++-'0');
    return *s || !n?0:n;
}
static size_t log_read_saved(efs_rc *rc) {
    efs_info info;
    size_t got=0;
    *rc=efs_stat(&fs,0,0,LOG_PATH,&info);
    if(*rc==EFS_MISSING) { *rc=EFS_OK; return 0; }
    if(*rc) return 0;
    if(info.kind!=EFS_FILE) { *rc=EFS_FORMAT; return 0; }
    /* Never more than the bound; a longer file keeps only its tail. */
    const uint64_t from=info.size>LOG_SAVE_BYTES?info.size-LOG_SAVE_BYTES:0;
    *rc=efs_read(&fs,0,LOG_PATH,from,log_old,(size_t)(info.size-from),&got);
    return *rc?0:got;
}
static void log_show(const char *arg) {
    const unsigned want=log_count(arg,LOG_SHOW);
    if(!want) { serial_write("usage: log [N]\n"); return; }
    uint64_t seq=klog.next>want?klog.next-want:1;
    if(seq<log_first(&klog)) seq=log_first(&klog);
    char text[LOG_TEXT+256]; /* fixed fields, subsystem.level and a cut mark */
    for(;seq<klog.next;seq++) {
        const log_entry *e=log_get(&klog,seq);
        const size_t n=e?log_format(e,klog_boot,text,sizeof(text)-1):0;
        if(!n) continue;
        text[n]=0;
        serial_write(text);
    }
    serial_write("log end next="); serial_dec(klog.next,1);
    serial_write(" first="); serial_dec(log_first(&klog),1); serial_write("\n");
}
static void log_save(void) {
    const char *why=0;
    efs_rc rc=EFS_OK;
    size_t old=0, n=0;
    uint64_t last=log_saved_through;
    const size_t bound=setting_get(&gk_settings,SET_LOG_SAVE_BYTES,SETTINGS_SYSTEM,0);
    if((why=maintenance_fenced())) {}
    else if((old=log_read_saved(&rc)),rc) why="unreadable";
    else if(!(n=log_persist(log_old,old,&klog,log_saved_through,klog_boot,log_new,
                            bound<sizeof(log_new)?bound:sizeof(log_new),&last))) why="empty";
    else why=system_publish(LOG_PATH,log_new,n,&rc);
    KLOG_BEGIN(LOG_LOG,why?LOG_WARN:LOG_INFO);
    if(why) {
        serial_write("EIDOLON_LOG_SAVE_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        serial_write("EIDOLON_LOG_SAVED through="); serial_dec(last,1);
        serial_write(" bytes="); serial_dec(n,1);
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
        log_saved_through=last;
    }
    KLOG_END();
}
static void log_saved(const char *arg) {
    const unsigned want=log_count(arg,LOG_SHOW);
    if(!want) { serial_write("usage: log saved [N]\n"); return; }
    efs_rc rc;
    const size_t n=log_read_saved(&rc);
    if(rc) { serial_write("log saved unreadable rc="); serial_hex_width((unsigned)rc,2); serial_write("\n"); return; }
    size_t at=n;
    unsigned lines=0;
    for(;at;--at) /* start of the last `want` lines */
        if(log_old[at-1]=='\n' && at!=n && ++lines==want) break;
    char one[2]={0,0};
    for(;at<n;at++) { one[0]=log_old[at]; serial_write(one); }
    serial_write("log saved end bytes="); serial_dec(n,1); serial_write("\n");
}
static void log_command(const char *cmd) {
    if(equals(cmd,"log save")) log_save();
    else if(equals(cmd,"log saved")) log_saved("");
    else if(prefix(cmd,"log saved ")) log_saved(cmd+10);
    else if(equals(cmd,"log autosave on") || equals(cmd,"log autosave off")) {
        if(setting_change(SET_LOG_AUTOSAVE,equals(cmd,"log autosave on")?"on":"off"))
            serial_write(equals(cmd,"log autosave on")?"log autosave on (saved before reboot)\n":
                                                        "log autosave off\n");
    }
    else if(equals(cmd,"log")) log_show("");
    else log_show(cmd+4);
}
