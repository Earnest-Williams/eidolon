#include "settings.h"

static const char *const layouts[]={"us","uk"};
static const char *const levels[]={"debug","info","warn","error"};
static const setting_def defs[SETTINGS_KEYS]={
    [SET_KEYBOARD_LAYOUT]={"keyboard.layout","PS/2 keyboard layout",SETTING_ENUM,0,0,1,layouts},
    [SET_LOG_AUTOSAVE]={"log.autosave","save the log to /system/log before reboot",SETTING_BOOL,0,0,1,0},
    [SET_LOG_CONSOLE]={"log.console","lowest log level shown on serial and screen",SETTING_ENUM,1,0,3,levels},
    [SET_LOG_SAVE_BYTES]={"log.save_bytes","bound on /system/log in bytes",SETTING_UINT,65536,4096,65536,0},
    [SET_STORAGE_INTERRUPTS]={"storage.interrupts","NVMe completions by MSI-X interrupt (off: polled)",SETTING_BOOL,1,0,1,0},
    [SET_KEYBOARD_LAYOUT_LOCKED]={"keyboard.layout_locked","force the system keyboard layout in all sandboxes",SETTING_BOOL,0,0,1,0},
    [SET_MODEL_WAIT_SECONDS]={"model.wait_seconds","longest wait for one model reply, in seconds",SETTING_UINT,300,1,3600,0},
    [SET_REPLAY_RECORD]={"replay.record","record native launches for replay (docs/native-replay.md)",SETTING_BOOL,0,0,1,0},
    [SET_REPLAY_RECORD_LOCKED]={"replay.record_locked","force the system replay.record in all sandboxes and launches",SETTING_BOOL,0,0,1,0},
    [SET_REPLAY_LOG_BYTES]={"replay.log_bytes","bound on one recording in bytes",SETTING_UINT,1048576,65536,16777216,0},
    [SET_LAUNCH_CALLS_PER_PERIOD]={"launch.calls_per_period","calls a launch may make in each 100 ms period",SETTING_UINT,16384,16,16384,0},
    [SET_LAUNCH_DRAFT_BYTES]={"launch.draft_bytes","maximum foreground replacement bytes",SETTING_UINT,1048576,4096,4194304,0},
    [SET_LAUNCH_OUTPUT_PER_PERIOD]={"launch.output_per_period","console bytes a launch may write in each 100 ms period",SETTING_UINT,73728,1024,73728,0},
};

const setting_def *setting_def_of(unsigned key) { return key<SETTINGS_KEYS?&defs[key]:0; }

static int same(const char *a,const char *b,size_t n) {
    for(size_t i=0;i<n;i++) if(!b[i] || a[i]!=b[i]) return 0;
    return !b[n];
}
static size_t length(const char *s) { size_t n=0; while(s[n]) ++n; return n; }

static int find_n(const char *name,size_t n) {
    for(unsigned k=0;k<SETTINGS_KEYS;k++) if(same(name,defs[k].name,n)) return (int)k;
    return -1;
}
int setting_find(const char *name) { return find_n(name,length(name)); }

void settings_init(settings *s) {
    for(unsigned l=0;l<SETTINGS_LEVELS;l++)
        for(unsigned k=0;k<SETTINGS_KEYS;k++) { s->explicit_value[l][k]=0; s->value[l][k]=0; }
}

uint32_t setting_get(const settings *s,unsigned key,unsigned level,unsigned *from) {
    if(key>=SETTINGS_KEYS) { if(from) *from=SETTINGS_LEVELS; return 0; }
    if(level>=SETTINGS_LEVELS) level=SETTINGS_LEVELS-1;
    for(unsigned l=level+1;l-->0;) {
        if(s->explicit_value[l][key]) { if(from) *from=l; return s->value[l][key]; }
    }
    if(from) *from=SETTINGS_LEVELS;
    return defs[key].fallback;
}

int setting_sandbox_allowed(unsigned key) { return key==SET_KEYBOARD_LAYOUT || key==SET_REPLAY_RECORD; }
int setting_sandbox_locked(const settings *system,unsigned key) {
    if(key==SET_KEYBOARD_LAYOUT) return setting_get(system,SET_KEYBOARD_LAYOUT_LOCKED,SETTINGS_SYSTEM,0)!=0;
    if(key==SET_REPLAY_RECORD) return setting_get(system,SET_REPLAY_RECORD_LOCKED,SETTINGS_SYSTEM,0)!=0;
    return 0;
}
uint32_t setting_for_sandbox(const settings *system,const settings *profile,unsigned key,unsigned *from) {
    if(profile && setting_sandbox_allowed(key) && !setting_sandbox_locked(system,key) &&
       profile->explicit_value[SETTINGS_SANDBOX][key]) {
        if(from) *from=SETTINGS_SANDBOX;
        return profile->value[SETTINGS_SANDBOX][key];
    }
    return setting_get(system,key,SETTINGS_SYSTEM,from);
}
int settings_sandbox_name_valid(const char *name) {
    unsigned n=0;
    for(;name[n];n++) {
        const char c=name[n];
        if(n==SETTINGS_SANDBOX_NAME ||
           !((c>='a' && c<='z') || (c>='0' && c<='9') || (n && c=='-'))) return 0;
    }
    return n!=0 && name[n-1]!='-';
}

static int parse_n(unsigned key,const char *t,size_t n,uint32_t *out) {
    const setting_def *d=setting_def_of(key);
    if(!d || !n) return 0;
    if(d->type==SETTING_BOOL) {
        if(same(t,"on",n) || same(t,"true",n) || same(t,"1",n)) { *out=1; return 1; }
        if(same(t,"off",n) || same(t,"false",n) || same(t,"0",n)) { *out=0; return 1; }
        return 0;
    }
    if(d->type==SETTING_ENUM) {
        for(uint32_t v=d->min;v<=d->max;v++) if(same(t,d->names[v],n)) { *out=v; return 1; }
        return 0;
    }
    uint64_t v=0;
    if(n>10) return 0;
    for(size_t i=0;i<n;i++) {
        if(t[i]<'0' || t[i]>'9') return 0;
        v=v*10+(unsigned)(t[i]-'0');
    }
    if(v<d->min || v>d->max) return 0;
    *out=(uint32_t)v;
    return 1;
}
int setting_parse(unsigned key,const char *text,uint32_t *out) {
    return parse_n(key,text,length(text),out);
}

void setting_format(unsigned key,uint32_t value,char out[SETTINGS_VALUE]) {
    const setting_def *d=setting_def_of(key);
    const char *name=!d?"?":d->type==SETTING_BOOL?(value?"on":"off"):
                     d->type==SETTING_ENUM?(value>=d->min && value<=d->max?d->names[value]:"?"):0;
    if(name) {
        size_t i=0;
        for(;name[i] && i<SETTINGS_VALUE-1;i++) out[i]=name[i];
        out[i]=0;
        return;
    }
    char digits[11];
    unsigned n=0;
    do { digits[n++]=(char)('0'+value%10); value/=10; } while(value);
    unsigned i=0;
    while(n) out[i++]=digits[--n];
    out[i]=0;
}

int setting_set(settings *s,unsigned level,unsigned key,uint32_t value) {
    const setting_def *d=setting_def_of(key);
    if(!d || level>=SETTINGS_LEVELS || value<d->min || value>d->max) return 0;
    s->explicit_value[level][key]=1; s->value[level][key]=value;
    return 1;
}
void setting_unset(settings *s,unsigned level,unsigned key) {
    if(level<SETTINGS_LEVELS && key<SETTINGS_KEYS) { s->explicit_value[level][key]=0; s->value[level][key]=0; }
}

size_t settings_save(const settings *s,unsigned level,char *out,size_t cap) {
    size_t at=0;
    if(level>=SETTINGS_LEVELS) return 0;
    for(unsigned k=0;k<SETTINGS_KEYS;k++) {
        if(!s->explicit_value[level][k]) continue;
        char v[SETTINGS_VALUE];
        setting_format(k,s->value[level][k],v);
        const size_t nn=length(defs[k].name), nv=length(v);
        if(at+nn+nv+2>cap) return 0;
        for(size_t i=0;i<nn;i++) out[at++]=defs[k].name[i];
        out[at++]='=';
        for(size_t i=0;i<nv;i++) out[at++]=v[i];
        out[at++]='\n';
    }
    return at;
}

/* A plain copy: assigning the struct would become a call to memcpy, which
   the freestanding kernels do not have. */
void settings_copy(settings *to,const settings *from) {
    volatile uint8_t *d=(volatile uint8_t *)to;
    const volatile uint8_t *s=(const volatile uint8_t *)from;
    for(size_t i=0;i<sizeof(settings);i++) d[i]=s[i];
}
static int load_level(settings *s,unsigned level,const char *text,size_t n,unsigned *ignored,int scoped) {
    *ignored=0;
    if(level>=SETTINGS_LEVELS || n>SETTINGS_TEXT) return -1;
    if(n && text[n-1]!='\n') return -1;
    settings fresh;
    settings_copy(&fresh,s);
    for(unsigned k=0;k<SETTINGS_KEYS;k++) setting_unset(&fresh,level,k);
    int loaded=0;
    for(size_t at=0;at<n;) {
        size_t end=at, eq=n;
        while(text[end]!='\n') { if(text[end]=='=' && eq==n) eq=end; ++end; }
        for(size_t i=at;i<end;i++) if((unsigned char)text[i]<0x20 || (unsigned char)text[i]>0x7e) return -1;
        if(eq==n) return -1;
        const int key=find_n(text+at,eq-at);
        uint32_t v;
        if(key<0 || (scoped && !setting_sandbox_allowed((unsigned)key)) ||
           !parse_n((unsigned)key,text+eq+1,end-eq-1,&v)) ++*ignored;
        else { setting_set(&fresh,level,(unsigned)key,v); ++loaded; }
        at=end+1;
    }
    settings_copy(s,&fresh);
    return loaded;
}

int settings_load(settings *s,unsigned level,const char *text,size_t n,unsigned *ignored) {
    return load_level(s,level,text,n,ignored,0);
}
int settings_load_sandbox(settings *s,const char *text,size_t n,unsigned *ignored) {
    return load_level(s,SETTINGS_SANDBOX,text,n,ignored,1);
}

/* Mirrors load_level's decision for one key=value line. */
static int loads(int key,const char *value,size_t n,int scoped) {
    uint32_t v;
    return key>=0 && (!scoped || setting_sandbox_allowed((unsigned)key)) &&
           parse_n((unsigned)key,value,n,&v);
}
size_t settings_unloaded(const char *text,size_t n,char *out,size_t cap,int scoped,
                         const settings *written,unsigned level,unsigned changed) {
    size_t used=0;
    if(written && level>=SETTINGS_LEVELS) return SETTINGS_UNKNOWN_OVERFLOW;
    for(size_t at=0;at<n;) {
        size_t end=at, eq=n;
        while(end<n && text[end]!='\n') { if(text[end]=='=' && eq==n) eq=end; ++end; }
        const int key=end<n && eq<end?find_n(text+at,eq-at):-1;
        const int superseded=key>=0 && ((unsigned)key==changed ||
            (written && written->explicit_value[level][key]));
        if(end<n && eq<end && !superseded && !loads(key,text+eq+1,end-eq-1,scoped)) {
            if(end+1-at>cap-used) return SETTINGS_UNKNOWN_OVERFLOW;
            for(size_t i=at;i<=end;i++) out[used++]=text[i];
        }
        at=end+1;
    }
    return used;
}
