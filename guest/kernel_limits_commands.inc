#define LIMIT_PATH "/system/launch-limits"
static int limit_memory(unsigned i) {
    return i==LIM_MEMORY || i==LIM_MEMORY_MAX || i==LIM_WORKSPACE;
}
static int limits_valid(const launch_policy *p) {
    const uint64_t *v=p->value;
    for(unsigned i=0;i<LIM_COUNT;i++) {
        if(!v[i]) return 0;
        if(limit_memory(i)) {
            if(v[i]%PAGE || v[i]>v[LIM_MEMORY_MAX]) return 0;
        } else if(v[i]>LIMIT_DURATION_MAX) return 0;
    }
    return p->revision && v[LIM_MEMORY_MAX]<=GU_LAUNCH_MEMORY_MAX &&
           v[LIM_DEFAULT]<=v[LIM_MAX] && v[LIM_COMPILER]<=v[LIM_MAX];
}
static void limits_boot(void) {
    efs_info info;
    launch_policy saved;
    size_t got=0;
    efs_rc rc=efs_stat(&fs,0,0,LIMIT_PATH,&info);
    if(rc==EFS_MISSING) return;
    if(rc || info.kind!=EFS_FILE || info.size!=sizeof(saved) ||
       efs_read(&fs,0,LIMIT_PATH,0,&saved,sizeof(saved),&got) ||
       got!=sizeof(saved) || !limits_valid(&saved)) {
        limits_unreadable=1;
        serial_write("EIDOLON_LIMITS_REFUSED reason=unreadable\n");
        return;
    }
    limits=saved;
}
static int limit_parse(unsigned i,const char *s,unsigned n,uint64_t *out) {
    unsigned digits=0;
    while(digits<n && s[digits]>='0' && s[digits]<='9') ++digits;
    uint64_t value,scale=1;
    if(!launch_decimal(s,digits,&value)) return 0;
    s+=digits;
    n-=digits;
    if(n && limit_memory(i)) {
        if(launch_is(s,n,"MiB")) scale=1048576;
        else if(launch_is(s,n,"KiB")) scale=1024;
        else return 0;
    } else if(n) {
        if(launch_is(s,n,"h")) scale=3600000;
        else if(launch_is(s,n,"m")) scale=60000;
        else if(launch_is(s,n,"s")) scale=1000;
        else if(!launch_is(s,n,"ms")) return 0;
    }
    if(value>UINT64_MAX/scale) return 0;
    *out=value*scale;
    return 1;
}
/* Parse a whole transaction before checking relationships between keys. */
static int limits_update(const char *args) {
    launch_policy next=limits;
    unsigned seen=0;
    while(*args) {
        const char *key=args;
        while(*args && *args!=' ') ++args;
        unsigned i=0;
        while(i<LIM_COUNT && !launch_is(key,(unsigned)(args-key),limit_names[i])) ++i;
        if(i==LIM_COUNT || !*args || (seen&(1u<<i))) return 0;
        seen|=1u<<i;
        const char *value=++args;
        while(*args && *args!=' ') ++args;
        if(!limit_parse(i,value,(unsigned)(args-value),&next.value[i])) return 0;
        if(*args) ++args;
    }
    ++next.revision;
    if(!seen || !limits_valid(&next)) return 0;
    limits=next;
    return 1;
}
static void limits_command(const char *args) {
    const char *why=0;
    if(limits_unreadable) why="unreadable";
    else if(equals(args," save")) {
        efs_rc rc=EFS_OK;
        why=maintenance_fenced();
        if(!why) why=system_publish(LIMIT_PATH,&limits,sizeof(limits),&rc);
    } else if(prefix(args," set ")) {
        if(!limits_update(args+5)) why="invalid-policy";
    } else if(*args && !equals(args," show")) why="usage";
    if(why) {
        serial_write("EIDOLON_LIMITS_REFUSED reason="); serial_write(why);
    } else {
        serial_write("EIDOLON_LIMITS revision="); serial_dec(limits.revision,1);
        for(unsigned i=0;i<LIM_COUNT;i++) {
            serial_write(" "); serial_write(limit_names[i]); serial_write("=");
            serial_dec(limits.value[i],1);
        }
    }
    serial_write("\n");
}
