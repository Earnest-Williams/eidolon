/* System settings, stored in /system/settings and applied at boot and on
   every change. A change is applied only once it is published. */
#define SETTINGS_PATH "/system/settings"
static settings gk_settings;
static char settings_text[SETTINGS_TEXT], settings_kept[SETTINGS_TEXT];
/* Lines for keys a newer build knows, or SETTINGS_UNKNOWN_OVERFLOW. */
static size_t settings_kept_n;
/* Only an absent or fully read store permits an implicit replacement. */
static efs_rc settings_load_error=EFS_STATE;
static void storage_interrupts(unsigned);
static void settings_apply(void) {
    console_set_layout(setting_get(&gk_settings,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,0)?KBD_UK:KBD_US);
    klog_console_level=setting_get(&gk_settings,SET_LOG_CONSOLE,SETTINGS_SYSTEM,0);
    storage_interrupts(setting_get(&gk_settings,SET_STORAGE_INTERRUPTS,SETTINGS_SYSTEM,0));
}
static efs_rc settings_read(const char *path,settings *result,unsigned sandbox,
                            size_t *got,int *loaded,unsigned *ignored) {
    efs_info info;
    *got=0; *loaded=0; *ignored=0;
    settings_init(result);
    efs_rc rc=efs_stat(&fs,0,0,path,&info);
    if(rc==EFS_MISSING) return EFS_OK;
    if(rc) return rc;
    if(info.kind!=EFS_FILE || info.size>sizeof(settings_text)) return EFS_FORMAT;
    rc=efs_read(&fs,0,path,0,settings_text,(size_t)info.size,got);
    if(rc || *got!=info.size) return rc?rc:EFS_IO;
    *loaded=sandbox?settings_load_sandbox(result,settings_text,*got,ignored):
                    settings_load(result,SETTINGS_SYSTEM,settings_text,*got,ignored);
    return *loaded<0?EFS_FORMAT:EFS_OK;
}
static void settings_boot(void) {
    size_t got;
    unsigned ignored;
    int loaded;
    settings_kept_n=0;
    const efs_rc rc=settings_read(SETTINGS_PATH,&gk_settings,0,&got,&loaded,&ignored);
    settings_load_error=rc;
    if(!rc) settings_kept_n=settings_unloaded(settings_text,got,settings_kept,sizeof(settings_kept),
                                              0,0,SETTINGS_SYSTEM,SETTINGS_KEYS);
    settings_apply();
    KLOG_BEGIN(LOG_KERNEL,rc || ignored?LOG_WARN:LOG_INFO);
    if(rc) {
        /* An unreadable store leaves every key at its default. */
        serial_write("EIDOLON_SETTINGS defaults reason=unreadable rc=");
        serial_hex_width((unsigned)rc,2);
    } else {
        serial_write("EIDOLON_SETTINGS system="); serial_dec((uint64_t)loaded,1);
        serial_write(" ignored="); serial_dec(ignored,1);
    }
    serial_write("\n");
    KLOG_END();
}
/* Set (value non-null) or clear one system setting: publish, then apply,
   then record who changed what in the log. Returns 1 when changed. */
static int setting_store(unsigned key,const char *value) {
    const setting_def *d=setting_def_of(key);
    if(settings_load_error) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_SETTING_REFUSED "); serial_write(d->name);
        serial_write(" settings-unreadable rc="); serial_hex_width((unsigned)settings_load_error,2);
        serial_write("; reboot to retry, or use settings reset to discard stored settings\n");
        KLOG_END();
        return 0;
    }
    uint32_t v=0;
    if(value && !setting_parse(key,value,&v)) {
        serial_write("setting refused: "); serial_write(d->name); serial_write(" cannot be ");
        serial_write(value); serial_write("\n");
        return 0;
    }
    settings next;
    settings_copy(&next,&gk_settings);
    if(value) setting_set(&next,SETTINGS_SYSTEM,key,v);
    else setting_unset(&next,SETTINGS_SYSTEM,key);
    size_t n=settings_save(&next,SETTINGS_SYSTEM,settings_text,sizeof(settings_text));
    efs_rc rc=EFS_OK;
    const char *why=maintenance_fenced();
    /* Append the kept lines only when proceeding and they fit; a refusal
       (fenced storage) must not copy anything. Lines for the key being
       changed, or for a key now written explicitly, are superseded. */
    size_t kept=0;
    if(!why) {
        if(!n && setting_def_of(key) && value) why="too-large"; /* known keys did not fit */
        else {
            kept=settings_kept_n==SETTINGS_UNKNOWN_OVERFLOW?SETTINGS_UNKNOWN_OVERFLOW:
                 settings_unloaded(settings_kept,settings_kept_n,settings_text+n,
                                   sizeof(settings_text)-n,0,&next,SETTINGS_SYSTEM,key);
            if(kept==SETTINGS_UNKNOWN_OVERFLOW) why="too-large";
            else n+=kept;
        }
    }
    if(!why) why=system_publish(SETTINGS_PATH,settings_text,n,&rc);
    if(!why) { /* the store now holds exactly these kept lines */
        bytes(settings_kept,settings_text+n-kept,kept);
        settings_kept_n=kept;
    }
    char was[SETTINGS_VALUE], now[SETTINGS_VALUE];
    unsigned from;
    setting_format(key,setting_get(&gk_settings,key,SETTINGS_SYSTEM,&from),was);
    KLOG_BEGIN(LOG_KERNEL,why?LOG_WARN:LOG_INFO);
    if(why) {
        serial_write("EIDOLON_SETTING_REFUSED "); serial_write(d->name); serial_write(" ");
        serial_write(why); serial_write(" rc="); serial_hex_width((unsigned)rc,2);
    } else {
        settings_copy(&gk_settings,&next);
        settings_apply();
        setting_format(key,setting_get(&gk_settings,key,SETTINGS_SYSTEM,0),now);
        serial_write("EIDOLON_SETTING "); serial_write(d->name); serial_write("="); serial_write(now);
        serial_write(value?" level=system":" level=default"); serial_write(" was="); serial_write(was);
        serial_write(" by=controller generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
    KLOG_END();
    return !why;
}
static int setting_change(unsigned key,const char *value) { return setting_store(key,value); }
/* The controller may explicitly replace the store with defaults. A refused
   or uncertain publication leaves the protection and running settings alone. */
static void settings_reset(void) {
    efs_rc rc=EFS_OK;
    const char *why=maintenance_fenced();
    if(!why) why=system_publish(SETTINGS_PATH,settings_text,0,&rc);
    if(why) {
        KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
        serial_write("EIDOLON_SETTINGS_RESET_REFUSED "); serial_write(why);
        serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
        KLOG_END();
        return;
    }
    settings_init(&gk_settings);
    settings_kept_n=0;
    settings_load_error=EFS_OK;
    settings_apply();
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    serial_write("EIDOLON_SETTINGS_RESET defaults published generation=");
    serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    KLOG_END();
}
/* Controller-owned settings profiles for ordinary native Luau launches.
   The name selects presentation only, not a worker ID, path or any rights. */
#define SANDBOX_SETTINGS_PREFIX "/system/sandbox."
typedef char sandbox_settings_path[sizeof(SANDBOX_SETTINGS_PREFIX)+SETTINGS_SANDBOX_NAME];
static char sandbox_kept[SETTINGS_TEXT];
static void sandbox_settings_file(const char *name,sandbox_settings_path path) {
    static const char stem[]=SANDBOX_SETTINGS_PREFIX;
    size_t n=sizeof(stem)-1;
    bytes(path,stem,n);
    for(size_t i=0;;i++) if(!(path[n+i]=name[i])) break;
}
static const char *sandbox_settings_word(const char *p,char *word,size_t cap) {
    size_t i=0;
    while(*p && *p!=' ') {
        if(i+1==cap) return 0;
        word[i++]=*p++;
    }
    word[i]=0;
    return i?p:0;
}
static void sandbox_settings_refused(const char *name,const char *reason,efs_rc rc) {
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_SANDBOX_SETTING_REFUSED profile="); serial_write(name);
    serial_write(" "); serial_write(reason);
    serial_write(" rc="); serial_hex_width((unsigned)rc,2); serial_write("\n");
    KLOG_END();
}
static efs_rc sandbox_settings_read(const char *name,settings *layer,size_t *got) {
    sandbox_settings_path path;
    int loaded;
    unsigned ignored;
    sandbox_settings_file(name,path);
    return settings_read(path,layer,1,got,&loaded,&ignored);
}
static uint32_t sandbox_layout(const settings *layer,unsigned *from) {
    /* An unreadable system store could have locked the key, so do not
       apply an override until the next trustworthy system-settings load. */
    return setting_for_sandbox(&gk_settings,settings_load_error?0:layer,SET_KEYBOARD_LAYOUT,from);
}
static void sandbox_settings_print(const char *name,const settings *layer,int changed) {
    unsigned from;
    char value[SETTINGS_VALUE];
    const uint32_t layout=sandbox_layout(layer,&from);
    setting_format(SET_KEYBOARD_LAYOUT,layout,value);
    serial_write(changed?"EIDOLON_SANDBOX_SETTING profile=":"sandbox setting profile=");
    serial_write(name); serial_write(" keyboard.layout="); serial_write(value);
    serial_write(from==SETTINGS_SANDBOX?" level=sandbox":from==SETTINGS_SYSTEM?" level=system":" level=default");
    if(setting_sandbox_locked(&gk_settings,SET_KEYBOARD_LAYOUT)) serial_write(" locked=system");
    if(changed) {
        serial_write(" by=controller generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
}
#ifdef EIDOLON_RESTORE_POINTS
static void publish_setting_print(const char *);
static void publish_setting_change(const char *,const char *);
#endif
static void sandbox_settings_command(const char *cmd) {
    const unsigned list=prefix(cmd,"settings "), set=prefix(cmd,"set ");
    char name[SETTINGS_SANDBOX_NAME+1], keyname[48];
    const char *p=sandbox_settings_word(cmd+(list?17:set?12:14),name,sizeof(name));
    if(!p || !settings_sandbox_name_valid(name)) {
        serial_write("sandbox profile must be 1-24 lowercase letters, digits or interior hyphens\n");
        return;
    }
    if(list) {
        if(*p) { serial_write("usage: settings sandbox NAME\n"); return; }
        settings layer;
        size_t got;
        const efs_rc rc=sandbox_settings_read(name,&layer,&got);
        if(rc) sandbox_settings_refused(name,"profile-unreadable",rc);
        if(settings_load_error) sandbox_settings_refused(name,"system-settings-unreadable",settings_load_error);
        sandbox_settings_print(name,rc?0:&layer,0);
#ifdef EIDOLON_RESTORE_POINTS
        publish_setting_print(name);
#endif
        return;
    }
    if(*p) p=sandbox_settings_word(p+1,keyname,sizeof(keyname)); else p=0;
    if(!p || (set?(*p!=' ' || !p[1]):*p!=0)) {
        serial_write(set?"usage: set sandbox NAME KEY VALUE\n":"usage: unset sandbox NAME KEY\n");
        return;
    }
#ifdef EIDOLON_RESTORE_POINTS
    if(equals(keyname,"publish.unasked")) {
        publish_setting_change(name,set?p+1:0); return;
    }
#endif
    const int key=setting_find(keyname);
    if(key<0 || !setting_sandbox_allowed((unsigned)key)) {
        sandbox_settings_refused(name,"key-not-sandbox-scoped",EFS_DENIED); return;
    }
    if(settings_load_error) {
        sandbox_settings_refused(name,"system-settings-unreadable",settings_load_error); return;
    }
    if(setting_sandbox_locked(&gk_settings,(unsigned)key)) {
        sandbox_settings_refused(name,"locked-by-system",EFS_DENIED); return;
    }
    uint32_t v=0;
    if(set && !setting_parse((unsigned)key,p+1,&v)) {
        sandbox_settings_refused(name,"invalid-value",EFS_FORMAT); return;
    }
    const char *why=maintenance_fenced();
    if(why) { sandbox_settings_refused(name,why,EFS_OK); return; }
    settings layer;
    size_t got;
    efs_rc rc=sandbox_settings_read(name,&layer,&got);
    if(rc) { sandbox_settings_refused(name,"profile-unreadable",rc); return; }
    if(!set) {
        unsigned from;
        (void)setting_for_sandbox(&gk_settings,&layer,(unsigned)key,&from);
        /* Inherited already: don't create an empty profile or publish a
           rewrite of an existing profile merely to remove an absent key.
           A line for this key that this build cannot load (a newer
           build's value) still needs the rewrite that removes it. */
        const size_t others=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),
                                              1,0,SETTINGS_SANDBOX,(unsigned)key);
        const size_t all=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),
                                           1,0,SETTINGS_SANDBOX,SETTINGS_KEYS);
        if(from!=SETTINGS_SANDBOX && others==all) {
            sandbox_settings_print(name,&layer,0);
            return;
        }
    }
    if(set) (void)setting_set(&layer,SETTINGS_SANDBOX,(unsigned)key,v);
    else setting_unset(&layer,SETTINGS_SANDBOX,(unsigned)key);
    /* Keep what this build does not load from the profile, except lines
       for this key or for a key the rewrite writes explicitly. */
    const size_t kept=settings_unloaded(settings_text,got,sandbox_kept,sizeof(sandbox_kept),1,
                                        &layer,SETTINGS_SANDBOX,(unsigned)key);
    size_t n=settings_save(&layer,SETTINGS_SANDBOX,settings_text,sizeof(settings_text));
    if((set && !n) || kept>sizeof(settings_text)-n) {
        sandbox_settings_refused(name,"too-large",EFS_LIMIT); return;
    }
    bytes(settings_text+n,sandbox_kept,kept);
    sandbox_settings_path path;
    sandbox_settings_file(name,path);
    why=system_publish(path,settings_text,n+kept,&rc);
    if(why) { sandbox_settings_refused(name,why,rc); return; }
    KLOG_BEGIN(LOG_KERNEL,LOG_INFO);
    sandbox_settings_print(name,&layer,1);
    KLOG_END();
}
static void sandbox_worker(const char *name) {
    if(!settings_sandbox_name_valid(name)) {
        serial_write("usage: eid PROFILE (1-24 lowercase letters, digits or hyphens)\n");
        return;
    }
    settings layer;
    size_t got;
    const efs_rc rc=sandbox_settings_read(name,&layer,&got);
    if(rc) sandbox_settings_refused(name,"profile-unreadable",rc);
    /* There is exactly one interactive worker. Install its launch option
       for this incarnation, including actual key decoding, and restore
       the controller's layout after all worker exit paths. */
    const unsigned saved=console_layout();
    const uint32_t selected=sandbox_layout(rc?0:&layer,0);
    console_set_layout(selected?KBD_UK:KBD_US);
    worker(0);
    console_set_layout(saved);
}
static void settings_command(const char *cmd) {
    if(prefix(cmd,"settings sandbox ") || prefix(cmd,"set sandbox ") || prefix(cmd,"unset sandbox ")) {
        sandbox_settings_command(cmd); return;
    }
    if(equals(cmd,"settings reset")) { settings_reset(); return; }
    if(equals(cmd,"settings")) {
        if(settings_load_error)
            serial_write("settings store unreadable; set and unset are disabled until reboot or settings reset\n");
        for(unsigned k=0;k<SETTINGS_KEYS;k++) {
            const setting_def *d=setting_def_of(k);
            unsigned from;
            char v[SETTINGS_VALUE];
            setting_format(k,setting_get(&gk_settings,k,SETTINGS_SYSTEM,&from),v);
            serial_write("setting "); serial_write(d->name); serial_write("="); serial_write(v);
            serial_write(from==SETTINGS_SYSTEM?" level=system":" level=default");
            serial_write(" -- "); serial_write(d->description); serial_write("\n");
        }
        return;
    }
    char name[48];
    const char *p=cmd+(prefix(cmd,"set ")?4:6);
    unsigned n=0;
    while(*p && *p!=' ' && n<sizeof(name)-1) name[n++]=*p++;
    name[n]=0;
    const int key=setting_find(name);
    if(key<0) { serial_write("unknown setting "); serial_write(name); serial_write("\n"); return; }
    if(prefix(cmd,"set ")) {
        if(*p!=' ' || !p[1]) { serial_write("usage: set KEY VALUE\n"); return; }
        (void)setting_change((unsigned)key,p+1);
    } else if(*p) serial_write("usage: unset KEY\n");
    else (void)setting_change((unsigned)key,0);
}
