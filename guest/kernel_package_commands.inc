#ifdef EIDOLON_GUEST_LUAU
static int prefix(const char *s,const char *p) {
    while(*p && *s==*p) { ++s; ++p; }
    return !*p;
}
#if EIDOLON_PKG_TEST
static int package_cut(void *unused) {
    (void)unused;
    serial_write("EIDOLON_PKG_CUT pre-publication\n");
    eidolon_park();
}
#endif
/* These labels identify supported execution profiles, not artifact hashes.
   Keep them distinct even when two profiles share a loader and disk format. */
static const char *package_profile(void) {
#if defined(EIDOLON_GUEST_NATIVE_PACKAGES)
    return "native-v2";
#elif defined(EIDOLON_GUEST_NATIVE)
    return "native-fixture";
#else
    return "compat-v2";
#endif
}
static int package_health(void *arg) {
#if defined(EIDOLON_GUEST_NATIVE) && !defined(EIDOLON_GUEST_NATIVE_PACKAGES)
    (void)arg;
    serial_write("EIDOLON_PKG_HEALTH_UNAVAILABLE native ABI fixture\n");
    return 0;
#else
    serial_write("EIDOLON_PKG_HEALTH_BEGIN unpublished catalog profile=");
    serial_write(package_profile()); serial_write("\n");
    int ok=worker(arg);
    serial_write(ok?"EIDOLON_PKG_HEALTH_PASS profile=":"EIDOLON_PKG_HEALTH_FAIL profile=");
    serial_write(package_profile()); serial_write("\n");
    return ok;
#endif
}
static void package_row(void *ctx,const pkg_report *r) {
    unsigned *rows=ctx;
    ++*rows;
    serial_write(r->type==PK_REPORT_DEPENDENCY?"  pins ":r->type==PK_REPORT_BLOCKER?"  pinned by ":"  ");
    serial_write(r->ref.name); serial_write(" "); serial_write(r->ref.version);
    if(r->type!=PK_REPORT_DEPENDENCY) {
        serial_write(r->active?" active":" retained");
        if(r->type==PK_REPORT_VERSION) {
            serial_write(r->strict?" EIDPKG2":" EIDPKG1");
            serial_write(" entry="); serial_write(r->entry);
        }
    }
    serial_write(" sha256=");
    for(unsigned i=0;i<32;i++) serial_hex_width(r->ref.hash[i],2);
    serial_write("\n");
}
static void package_query(char *cmd,unsigned op) {
    char *version=0;
    if(op!=PK_QUERY_LIST) {
        version=cmd;
        while(*version && *version!=' ') ++version;
        if(!*version) { serial_write("usage: pkg show / why NAME VERSION\n"); return; }
        *version++=0;
    }
    unsigned rows=0;
    serial_write("EIDOLON_PKG_INSPECT committed generation=");
    serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    int rc=pkg_inspect(&fs,op,cmd,version,package_row,&rows);
    if(rc) {
        serial_write("EIDOLON_PKG_INSPECT_REFUSED rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        if(!rows) serial_write("  no installed versions\n");
        else if(op==PK_QUERY_PINS && rows==1) serial_write("  no installed dependents\n");
        serial_write("EIDOLON_PKG_INSPECT_OK\n");
    }
}
#ifdef EIDOLON_PKG_OBJECTS
static void package_retire(char *cmd) {
    char *version=cmd;
    while(*version && *version!=' ') ++version;
    const char *why="usage: remove NAME VERSION";
    pkg_report blocker={0};
    int rc=ES_PATH;
    if(*version) {
        *version++=0;
        if(worker_draft_pending(&worker_sandbox)) { rc=ES_STATE; why="worker-draft-pending"; }
        else rc=pkg_retire(&fs,cmd,version,&why,&blocker);
    }
    if(rc) {
        serial_write("EIDOLON_PKG_REFUSED "); serial_write(why);
        if(blocker.type==PK_REPORT_BLOCKER) {
            serial_write(" by "); serial_write(blocker.ref.name); serial_write(" ");
            serial_write(blocker.ref.version); serial_write(blocker.active?" active":" retained");
        }
        serial_write("\n");
    } else {
        serial_write("EIDOLON_PKG_REMOVED "); serial_write(cmd); serial_write(" ");
        serial_write(version); serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    }
}
#endif
#ifdef EIDOLON_PKG_RECODE
static eo_hold held_object;
static uint8_t object_plain[OC_MAX];
static int object_digit(char c) {
    if(c>='0' && c<='9') return c-'0';
    return c>='a' && c<='f'?c-'a'+10:-1;
}
static void object_command(const char *arg,unsigned op,int cut) {
    uint8_t digest[32];
    unsigned mode=0;
    int rc=EFS_PATH_ERROR;
    const char *event="refused";
    if(worker_draft_pending(&worker_sandbox)) rc=EFS_STATE;
    else if(op==3) {
        mode=held_object.mode;
        rc=eo_hold_finish(&fs,&held_object,object_plain,sizeof(object_plain));
        event="resumed";
    } else if(op==4) {
        rc=eo_hold_drop(&fs,&held_object);
        event="released";
    } else {
        for(unsigned i=0;i<32;i++) {
            int a=object_digit(*arg);
            if(a<0) goto result;
            ++arg;
            int b=object_digit(*arg);
            if(b<0) goto result;
            ++arg;
            digest[i]=(uint8_t)(16*a+b);
        }
        if(op==0) {
            if(*arg++!=' ') goto result;
            char path[EFS_PATH]="/work/recode/";
            size_t i=13;
            for(;*arg;arg++) {
                char c=*arg;
                if(i>=45 || !((c>='a' && c<='z') || (c>='0' && c<='9') || c=='-')) goto result;
                path[i++]=c;
            }
            if(i==13) goto result;
            path[i]=0;
            efs_prepublished hook=0;
#if EIDOLON_PKG_TEST
            if(cut) hook=package_cut;
#else
            (void)cut;
#endif
            rc=eo_recode(&fs,digest,path,object_plain,sizeof(object_plain),hook);
            event="published";
        } else if(!*arg && op==1) {
            rc=eo_hold_open(&fs,digest,&held_object);
            mode=held_object.mode;
            event="held";
        } else if(!*arg && op==2) {
            rc=eo_verify(&fs,digest,object_plain,sizeof(object_plain),&mode);
            event="verified";
        }
    }
result:
    serial_write("EIDOLON_OBJECT ");
    if(rc) {
        serial_write("refused rc="); serial_hex_width((unsigned)rc,2);
    } else {
        serial_write(event);
        if(mode) { serial_write(" codec="); serial_write(eo_mode_name(mode)); }
        serial_write(" generation="); serial_hex_width(efs_generation(&fs),4);
    }
    serial_write("\n");
}
#endif
static void package_command(char *cmd,int cut,int activate,int checked) {
    const char *reason="usage: install[-checked] / activate[-checked] NAME VERSION [BOOLEAN_EXPRESSION]";
    char *version=cmd;
    while(*version && *version!=' ') ++version;
    int rc=ES_PATH;
    if(*version) {
        *version++=0;
        char *check=version;
        while(*check && *check!=' ') ++check;
        if(checked && *check) *check++=0;
        if(worker_draft_pending(&worker_sandbox)) { reason="worker-draft-pending"; rc=ES_STATE; }
        else {
            efs_prepublished hook=0;
#if EIDOLON_PKG_TEST
            if(cut) hook=package_cut;
#else
            (void)cut;
#endif
            gu_health health;
            clear(&health,sizeof(health));
            unsigned n=0;
            while(n<PK_LABEL && cmd[n]) ++n;
            bytes(health.package,cmd,n);
            if(checked) {
                n=0;
                while(check[n]) ++n;
                bytes(health.expression,check,n);
            }
            rc=activate?pkg_activate(&fs,cmd,version,checked?package_health:0,hook,&health,&reason):
                        pkg_install(&fs,cmd,version,checked?package_health:0,hook,&health,&reason);
        }
    }
    if(rc) {
        serial_write("EIDOLON_PKG_REFUSED "); serial_write(reason); serial_write(" rc=");
        serial_hex_width((unsigned)rc,2); serial_write("\n");
    } else {
        serial_write(activate?"EIDOLON_PKG_ACTIVATED ":"EIDOLON_PKG_INSTALLED "); serial_write(cmd); serial_write(" ");
        serial_write(version); serial_write(" generation="); serial_hex_width(efs_generation(&fs),4); serial_write("\n");
    }
}

static void package_checked_for(char *cmd,int activate) {
    char *rest=cmd;
    while(*rest && *rest!=' ') ++rest;
    if(*rest) *rest++=0;
    if(!equals(cmd,package_profile())) {
        serial_write("EIDOLON_PKG_REFUSED runtime-profile active=");
        serial_write(package_profile()); serial_write("\n");
        return;
    }
    package_command(rest,0,activate,1);
}

#endif
