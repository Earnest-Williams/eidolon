#include "native_user.h"

static void say(const char *s) {
    unsigned n=0;
    while(s[n]) ++n;
    if(!en_write(s,n)) en_exit(11);
}
static void number(uint64_t v) {
    char text[24];
    unsigned at=sizeof(text);
    do { text[--at]=(char)('0'+v%10); v/=10; } while(v);
    en_write(text+at,sizeof(text)-at);
}
static int same(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static const char *cap_name(uint64_t kind) {
    switch(kind) {
        case GU_CAP_CONSOLE: return "console";
        case GU_CAP_INPUT: return "input";
        case GU_CAP_CLOCK: return "clock";
        case GU_CAP_RANDOM: return "random";
        case GU_CAP_FILE_READ: return "file";
        case GU_CAP_SPAWN: return "spawn";
        case GU_CAP_THREADS: return "threads";
        case GU_CAP_DIR_READ: return "dir";
        case GU_CAP_FILE_WRITE: return "write";
    }
    return "unknown";
}
static void probe_memory(void) {
    unsigned char *first=en_map(GU_ANON_LOW,EN_PAGE);
    unsigned char *second=first?en_map(GU_ANON_LOW+EN_PAGE,EN_PAGE):0;
    if(first) first[0]=1;
    if(second) second[0]=2;
    say("\nLAUNCH MAP ");
    say(first && second?"OK":"DENIED");
    if(first) en_unmap(first,EN_PAGE);
    if(second) en_unmap(second,EN_PAGE);
}
static void probe_file(uint64_t handle) {
    char text[GU_ARG_BYTES_MAX+1];
    size_t got=0;
    say("\nLAUNCH FILE ");
    if(en_cap_read(handle,0,text,sizeof(text)-1,&got)) {
        for(size_t i=0;i<got;i++) if(text[i]=='\n' || text[i]=='\r') text[i]='.';
        text[got]=0;
        say(text);
        /* Reading at the end succeeds with no bytes; it is not a refusal. */
        size_t more=1;
        char probe[8];
        say(en_cap_read(handle,got,probe,sizeof(probe),&more) && !more?" EOF":" EOF-REFUSED");
    } else say("DENIED");
}
static unsigned length(const char *s) {
    unsigned n=0;
    while(s[n]) ++n;
    return n;
}
static int dir_read(uint64_t file,char *text,size_t cap) {
    size_t got=0;
    if(!en_cap_read(file,0,text,cap-1,&got)) return 0;
    for(size_t i=0;i<got;i++) if(text[i]=='\n' || text[i]=='\r') text[i]='.';
    text[got]=0;
    return 1;
}
static void dir_list(uint64_t dir,const char *path,const char *label) {
    gu_dir_entry e;
    uint64_t i=0;
    while(en_dir_entry(dir,path,length(path),i,&e)) {
        say("\nLAUNCH DIR ");
        say(label);
        say(" ");
        en_write(e.name,e.name_length);
        say(e.kind==GU_DIR_DIRECTORY?" dir ":" file ");
        number(e.size);
        ++i;
    }
    say("\nLAUNCH DIR ");
    say(label);
    say(" END ");
    number(i);
}
static void probe_dir(uint64_t dir) {
    char text[GU_ARG_BYTES_MAX+1];
    dir_list(dir,"","ENTRY");
    dir_list(dir,"sub","SUB");
    static const char *const names[]={"a.txt","sub/b.txt"};
    for(unsigned i=0;i<2;i++) {
        const uint64_t f=en_dir_open(dir,names[i],length(names[i]));
        say("\nLAUNCH DIR READ ");
        say(names[i]);
        say(" ");
        say(f && dir_read(f,text,sizeof(text))?text:"DENIED");
        if(f && !en_cap_close(f)) say(" CLOSE-REFUSED");
        if(f && dir_read(f,text,sizeof(text))) say(" READ-AFTER-CLOSE");
    }
    /* The resident, not this program, refuses every escape. */
    static const char *const bad[]={"../data.txt","sub/../a.txt","sub","absent","/work/data.txt","./a.txt"};
    unsigned refused=0;
    for(unsigned i=0;i<6;i++) refused+=en_dir_open(dir,bad[i],length(bad[i]))==0;
    gu_dir_entry e;
    refused+=!en_dir_entry(dir,"..",2,0,&e);
    refused+=!en_dir_entry(dir+1,"",0,0,&e);
    say("\nLAUNCH DIR REFUSED ");
    number(refused);
}
static uint64_t dir_handle;
static void require_dir(int ok) {
    if(!ok) { say("\nLAUNCH DIR CHECK FAILED\n"); en_exit(33); }
}
static void dir_pin(void) {
    /* The fixture replaces a.txt just after this open is pinned. */
    char text[GU_ARG_BYTES_MAX+1];
    const uint64_t f=en_dir_open(dir_handle,"a.txt",5);
    require_dir(f && dir_read(f,text,sizeof(text)) && same(text,"alpha bytes."));
    const uint64_t g=en_dir_open(dir_handle,"a.txt",5);
    require_dir(g && g!=f && dir_read(g,text,sizeof(text)) && same(text,"replaced after open."));
    require_dir(dir_read(f,text,sizeof(text)) && same(text,"alpha bytes."));
    say("\nLAUNCH DIR PIN KEPT NEWER OPEN SEES NEW");
}
static void dir_stale(void) {
    /* The fixture moves the granted directory at the first listing. */
    char text[GU_ARG_BYTES_MAX+1];
    gu_dir_entry e;
    const uint64_t f=en_dir_open(dir_handle,"a.txt",5);
    require_dir(f!=0);
    require_dir(!en_dir_entry(dir_handle,"",0,0,&e));
    require_dir(!en_dir_open(dir_handle,"a.txt",5));
    require_dir(dir_read(f,text,sizeof(text)));
    say("\nLAUNCH DIR STALE REFUSED OPEN FILE KEPT");
}
static void dir_limit(void) {
    uint64_t held[GU_LAUNCH_OPEN_MAX];
    for(unsigned i=0;i<GU_LAUNCH_OPEN_MAX;i++) {
        held[i]=en_dir_open(dir_handle,"a.txt",5);
        require_dir(held[i]!=0);
        for(unsigned j=0;j<i;j++) require_dir(held[j]!=held[i]);
    }
    require_dir(!en_dir_open(dir_handle,"a.txt",5));
    require_dir(en_cap_close(held[0]) && !en_cap_close(held[0]));
    const uint64_t again=en_dir_open(dir_handle,"a.txt",5);
    /* A closed handle is never handed out again. */
    for(unsigned i=0;i<GU_LAUNCH_OPEN_MAX;i++) require_dir(again!=held[i]);
    require_dir(again!=0);
    say("\nLAUNCH DIR LIMIT CLOSE REOPEN OK");
}
static void dir_revoke(void) {
    char text[GU_ARG_BYTES_MAX+1];
    gu_dir_entry e;
    const uint64_t f=en_dir_open(dir_handle,"a.txt",5);
    require_dir(f && dir_read(f,text,sizeof(text)));
    say("DIR BEFORE LIVE REVOKE\n");
    while(dir_read(f,text,sizeof(text)) || en_dir_entry(dir_handle,"",0,0,&e))
        for(volatile unsigned j=0;j<4000;j++) __asm__ volatile("pause");
    say("DIR REFUSED AFTER LIVE REVOKE\n");
}
static void dir_revoke_child(void) {
    /* Handles: 1 the executable, 2 the directory, then the opened file. */
    const uint64_t f=en_dir_open(dir_handle,"a.txt",5);
    gu_child_status status={0,0,0};
    gu_spawn_request q={1,3000,0,0,{0,0},0,0,0};
    q.files[0]=f;
    require_dir(f!=0);
    const uint64_t child=en_spawn(&q);
    require_dir(child!=0 && en_cap_close(f));
    say("DIR CHILD HOLDS OPENED FILE\n");
    unsigned state;
    while((state=en_child_wait(child,500,&status))==GU_CHILD_PENDING) {}
    require_dir(state==GU_CHILD_COMPLETE && status.reason==GU_CHILD_EXIT && status.status==34 &&
                en_child_close(child));
    say("DIR REVOKE REACHED CHILD\n");
}
static void write_replace(const gu_startup *startup) {
    static const char first[]="first proposal\n", second[]="written by launch\n";
    char text[GU_ARG_BYTES_MAX+1];
    uint64_t w=0, r=0;
    require_dir(en_cap(startup,GU_CAP_FILE_WRITE,&w));
    /* A later write replaces the staged one; a stray handle is refused. */
    require_dir(en_cap_write(w,0,first,sizeof(first)-1,0));
    require_dir(en_cap_write(w,0,second,sizeof(second)-1,0));
    require_dir(!en_cap_write(w+50,0,second,sizeof(second)-1,0));
    require_dir(!en_cap_write(w,0,second,0,1));
    say("\nLAUNCH WRITE STAGED REPLACED");
    /* Nothing is published while the program runs. */
    if(en_cap(startup,GU_CAP_FILE_READ,&r) && dir_read(r,text,sizeof(text))) {
        say(" UNPUBLISHED ");
        say(text);
    }
}
static void write_at(const gu_startup *startup,uint64_t offset) {
    static const char patch[]="XY";
    char original[sizeof(patch)-1];
    size_t got=0;
    uint64_t w=0, r=0;
    require_dir(en_cap(startup,GU_CAP_FILE_WRITE,&w));
    require_dir(en_cap(startup,GU_CAP_FILE_READ,&r));
    require_dir(en_cap_write(w,offset,patch,sizeof(patch)-1,1));
    require_dir(en_cap_read(r,offset,original,sizeof(original),&got) && got==sizeof(original));
    say("\nLAUNCH WRITE-AT UNPUBLISHED ");
    en_write(original,got);
    say("\n");
}
static unsigned local_apic(void) {
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    return b>>24;
}
static void require_child(int ok) {
    if(!ok) { say("PROCESS CHECK FAILED\n"); en_exit(29); }
}
static gu_child_status collect(uint64_t handle) {
    gu_child_status status={0,0,0};
    require_child(handle && en_child_wait(handle,1200,&status)==GU_CHILD_COMPLETE);
    require_child(status.receipt==handle && en_child_close(handle));
    return status;
}
static _Noreturn void child_main(const gu_startup *startup) {
    uint64_t unused;
    const int clock=en_cap(startup,GU_CAP_CLOCK,&unused), random=en_cap(startup,GU_CAP_RANDOM,&unused);
    if(clock && random) {
        (void)en_call(GU_VM_MAP_REQUIRED,GU_ANON_LOW,EN_PAGE,0);
        en_exit(28);
    }
    if(clock) __asm__ volatile("ud2");
    if(en_cap(startup,GU_CAP_SPAWN,&unused)) {
        const gu_spawn_request nested={1,400,0,GU_CAP_RANDOM,{0,0},0,0,0};
        const uint64_t grandchild=en_spawn(&nested);
        if(!grandchild) en_exit(27);
        for(;;) __asm__ volatile("pause");
    }
    if(random) for(;;) __asm__ volatile("pause");
    if(en_cap(startup,GU_CAP_FILE_READ,&unused)) {
        char data[20];
        size_t got=0;
        /* A file its parent opened through a directory grant: hold it
           until the directory is revoked, then report that. */
        if(en_cap_read(unused,0,data,sizeof(data),&got) && got==12 && data[0]=='a') {
            while(en_cap_read(unused,0,data,sizeof(data),&got))
                for(volatile unsigned j=0;j<4000;j++) __asm__ volatile("pause");
            en_exit(34);
        }
        gu_time t;
        const gu_spawn_request forbidden={1,50,0,0,{0,0},0,0,0};
        if(!en_cap_read(unused,0,data,sizeof(data),&got) || got!=14 ||
           data[0]!='g' || data[13]!='\n' ||
           en_cap_read(2,0,data,sizeof(data),&got) || en_clock(GU_CLOCK_MONOTONIC,&t) ||
           en_spawn(&forbidden)) en_exit(26);
    }
    if(en_cap(startup,GU_CAP_CONSOLE,&unused)) {
        /* The virtual profile (replay R4) names no core: this reads 0 on
           every core, and the kernel's AP line says where the child ran. */
        say("SUBPOOL CHILD APIC "); number(local_apic()); say("\n");
    }
    en_exit(23);
}
/* Replay R0: each kind of call, for the invariant checker. The test
   answers the line and the first key; the second key wait expires. */
enum { REPLAY_WORDS=3*EN_PAGE/8 };
static void replay_calls(void) {
    /* Data the kernel must not touch, on pages of its own (statics would
       count against the smallest memory budgets other gates use). */
    uint64_t *data=en_map(GU_ANON_LOW+8*EN_PAGE,3*EN_PAGE);
    require_child(data!=0);
    for(unsigned i=0;i<REPLAY_WORDS;i++) data[i]=i*UINT64_C(0x9e3779b97f4a7c15)+1;
    gu_time t;
    unsigned char noise[16];
#ifdef LAUNCH_REPLAY_CHANGED
    /* Replay R2's rebuilt image: one call changed, a random read for the
       wall clock, so comparison diverges at that call. */
    require_child(en_clock(GU_CLOCK_MONOTONIC,&t) && en_random(noise,1));
#else
    require_child(en_clock(GU_CLOCK_MONOTONIC,&t) && en_clock(GU_CLOCK_WALL,&t)>=0);
#endif
    require_child(en_random(noise,sizeof(noise)));
    unsigned char *p=en_map(GU_ANON_LOW,2*EN_PAGE);
    require_child(p!=0);
    for(unsigned i=0;i<2*EN_PAGE;i++) p[i]=(unsigned char)(i*7+1);
    require_child(en_call(GU_VM_QUERY,(uintptr_t)p,2*EN_PAGE,GU_PERM_WRITE)==1);
    require_child(en_unmap(p+EN_PAGE,EN_PAGE));
    char line[GU_LINE_BYTES];
    const int n=en_line(line,GU_PROMPT_C);
    require_child(n>0 && n<GU_LINE_BYTES);
    say("REPLAY LINE "); en_write(line,(size_t)n); say("\n");
    gu_key key;
    require_child(en_key_capture(1));
    require_child(en_key_next(GU_KEY_WAIT_MAX,&key));
    say("REPLAY KEY "); number(key.key); say("\n");
    require_child(!en_key_next(50,&key));
    say("REPLAY KEY EXPIRED\n");
    (void)en_key_layout();
    /* A child that spins until its time runs out, so the wait is
       answered later, when the child ends. */
    const gu_spawn_request q={1,300,1048576,GU_CAP_RANDOM,{0,0},0,0,0};
    const gu_child_status c=collect(en_spawn(&q));
    require_child(c.reason==GU_CHILD_TIMEOUT);
    say("REPLAY CHILD TIMEOUT\n");
    const gu_spawn_request spinner={1,20000,1048576,GU_CAP_RANDOM,{0,0},0,0,0};
    const uint64_t h=en_spawn(&spinner);
    require_child(h && en_child_end(h));
    require_child(collect(h).reason==GU_CHILD_ENDED);
    require_child(en_call(GU_VM_MAP_REQUIRED,GU_ANON_LOW+4*EN_PAGE,EN_PAGE,0)==1);
    (void)en_call(GU_BUDGET,0,0,0);
    require_child(!en_call(GU_PUBLISH,0,0,0));
    require_child(!en_call(42,0,0,0)); /* GU_MODEL_AVAILABLE: no model link here */
    (void)en_call(30,0,0,0);           /* GU_JOB_START: not a kept job */
    for(unsigned i=0;i<REPLAY_WORDS;i++) require_child(data[i]==i*UINT64_C(0x9e3779b97f4a7c15)+1);
    say("REPLAY CALLS DONE\n");
}
/* A kernel that breaks the invariant on request (the check image only). */
static void replay_break(uint64_t how) {
    volatile uint64_t target=0x5a;
    (void)en_call(250,how,(uintptr_t)&target,0);
    say("REPLAY BREAK RETURNED\n");
}
static void process_probe(void) {
    gu_spawn_request q={1,350,0,0,{2,0},0,0,0};
    gu_child_status status={0,0,0};
    q.capabilities=GU_CAP_INPUT;
    require_child(!en_spawn(&q));
    q.capabilities=0;
    q.executable=3;
    require_child(!en_spawn(&q));
    q.executable=1;
    q.files[0]=3;
    require_child(!en_spawn(&q));
    q.files[0]=2;
    q.time_ms=60000;
    require_child(!en_spawn(&q));
    q.time_ms=350;
    q.memory_bytes=40*1024*1024;
    require_child(!en_spawn(&q));
    q.memory_bytes=0;
    const uint64_t ok=en_spawn(&q);
    status=collect(ok);
    require_child(status.reason==GU_CHILD_EXIT && status.status==23);
    require_child(en_child_wait(ok,0,&status)==GU_CHILD_REFUSED);
    say("PROCESS SUBSET EXIT STALE OK\n");
    q.files[0]=0;
    q.capabilities=GU_CAP_CLOCK;
    status=collect(en_spawn(&q));
    require_child(status.reason==GU_CHILD_FAULT);
    q.capabilities=GU_CAP_CLOCK|GU_CAP_RANDOM;
    status=collect(en_spawn(&q));
    require_child(status.reason==GU_CHILD_OOM);
    say("PROCESS FAULT OOM OK\n");
    q.capabilities=GU_CAP_RANDOM;
    q.time_ms=100;
    const uint64_t spinning=en_spawn(&q);
    require_child(spinning && en_child_wait(spinning,0,&status)==GU_CHILD_PENDING);
    require_child(en_child_wait(spinning,1,&status)==GU_CHILD_PENDING);
    status=collect(spinning);
    require_child(status.reason==GU_CHILD_TIMEOUT);
    say("PROCESS PREEMPT AND WAIT OK\n");
    q.capabilities=GU_CAP_SPAWN|GU_CAP_RANDOM;
    q.files[0]=1;
    q.time_ms=900;
    q.memory_bytes=2*1024*1024;
    const uint64_t tree=en_spawn(&q);
    require_child(tree);
    require_child(en_child_wait(tree,30,&status)==GU_CHILD_PENDING);
    require_child(en_child_end(tree));
    status=collect(tree);
    require_child(status.reason==GU_CHILD_ENDED);
    q.capabilities=0;
    q.files[0]=2;
    q.time_ms=350;
    status=collect(en_spawn(&q));
    require_child(status.reason==GU_CHILD_EXIT && status.status==23);
    say("PROCESS TREE END RESTORED OK\n");
}
static unsigned thread_ready[2], thread_release, thread_failed;
/* Initialized data keeps the small statics on a page with file bytes, so
   this fixture needs no memory budget to start. */
static volatile unsigned data_marker=0x4c41554e;
#ifdef LAUNCH_STATICS_BYTES
/* Zero-filled statics far past the image window: mapped as anonymous
   memory and charged to the launch's memory budget. */
static volatile uint8_t statics[LAUNCH_STATICS_BYTES];
static void statics_probe(void) {
    for(uint64_t i=0;i<LAUNCH_STATICS_BYTES;i+=EN_PAGE) if(statics[i]) en_exit(40);
    for(uint64_t i=0;i<LAUNCH_STATICS_BYTES;i+=EN_PAGE) statics[i]=(uint8_t)(i>>12);
    for(uint64_t i=0;i<LAUNCH_STATICS_BYTES;i+=EN_PAGE) if(statics[i]!=(uint8_t)(i>>12)) en_exit(41);
    say("LAUNCH STATICS ");
    number(LAUNCH_STATICS_BYTES>>20);
    say(" MIB ZERO WRITTEN READ OK\n");
}
static void statics_sparse(void) {
    const uint64_t aligned=(-(uintptr_t)statics)&(EN_PAGE-1);
    const uint64_t offsets[]={aligned+EN_PAGE,aligned+LAUNCH_STATICS_BYTES/2,
                              aligned+LAUNCH_STATICS_BYTES-2*EN_PAGE};
    for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);i++) {
        const uint64_t at=offsets[i];
        if(statics[at] || statics[at+EN_PAGE-1]) en_exit(72);
        statics[at]=(uint8_t)(i+1);
    }
    for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);i++)
        if(statics[offsets[i]]!=i+1) en_exit(73);
    say("LAUNCH SPARSE STATICS READY\n");
}
#endif
/* Map the whole budget in 2 MiB batches, write and read back every page,
   check that one more page is refused, and give it all back. */
static void map_big(const gu_startup *startup) {
    const uint64_t window=GU_RT_WINDOW_END-GU_ANON_LOW;
    uint64_t bytes=startup->memory_bytes<window?startup->memory_bytes:window;
    bytes&=~(uint64_t)(GU_NATIVE_MAP_BATCH-1);
    for(uint64_t at=0;at<bytes;at+=GU_NATIVE_MAP_BATCH)
        if(!en_map(GU_ANON_LOW+at,GU_NATIVE_MAP_BATCH)) { say("LAUNCH BIG MAP SHORT\n"); en_exit(42); }
    if(bytes<window && en_map(GU_ANON_LOW+bytes,EN_PAGE)) { say("LAUNCH BIG MAP OVER BUDGET\n"); en_exit(43); }
    for(uint64_t at=0;at<bytes;at+=EN_PAGE) {
        volatile uint64_t *p=(volatile uint64_t *)(uintptr_t)(GU_ANON_LOW+at);
        if(p[0] || p[511]) en_exit(44);
        p[0]=at^UINT64_C(0x5a5a5a5a5a5a5a5a);
        p[511]=~at;
    }
    for(uint64_t at=0;at<bytes;at+=EN_PAGE) {
        volatile uint64_t *p=(volatile uint64_t *)(uintptr_t)(GU_ANON_LOW+at);
        if(p[0]!=(at^UINT64_C(0x5a5a5a5a5a5a5a5a)) || p[511]!=~at) en_exit(45);
    }
    if(!en_unmap((void *)(uintptr_t)GU_ANON_LOW,bytes)) en_exit(46);
    say("LAUNCH BIG MAP ");
    number(bytes>>20);
    say(" MIB WRITTEN READ RETURNED OK\n");
}
static void map_reserve(const gu_startup *startup,unsigned mode) {
    const uint64_t n=startup->memory_bytes;
    const uint64_t one_mib=UINT64_C(1024)*1024;
    if(n<=one_mib || !en_map(GU_ANON_LOW,n) ||
       !en_call(GU_VM_QUERY,GU_ANON_LOW,n,GU_PERM_WRITE) ||
       en_call(GU_VM_QUERY,GU_ANON_LOW,n,GU_PERM_EXEC) ||
       en_map(GU_ANON_LOW+n-EN_PAGE,EN_PAGE) ||
       en_map(GU_ANON_LOW+n,EN_PAGE)) en_exit(74);
    say("LAUNCH RESERVATION READY\n");
    const uint64_t touched=mode==2?n:one_mib;
    const uint64_t at=mode==2?0:n-one_mib;
    volatile uint8_t *p=(volatile uint8_t *)(uintptr_t)(GU_ANON_LOW+at);
    for(uint64_t off=0;off<touched;off+=EN_PAGE) {
        if(p[off] || p[off+EN_PAGE-1]) en_exit(75);
        p[off]=(uint8_t)(off/EN_PAGE);
    }
    if(mode==2) en_exit(76);
    for(uint64_t off=0;off<touched;off+=EN_PAGE)
        if(p[off]!=(uint8_t)(off/EN_PAGE)) en_exit(77);
    say("LAUNCH RESERVATION TOUCHED 1 MIB\n");
    if(mode==1) for(;;) __asm__ volatile("pause");
    if(!en_unmap((void *)(uintptr_t)GU_ANON_LOW,n) ||
       en_call(GU_VM_QUERY,GU_ANON_LOW+n-EN_PAGE,1,0)) en_exit(78);
    if(!en_map(GU_ANON_LOW+n-EN_PAGE,EN_PAGE)) en_exit(79);
    if(p[one_mib-EN_PAGE]) en_exit(80);
}
static void resident_touch(const gu_startup *startup) {
    const uint64_t n=startup->memory_bytes;
    volatile uint8_t *p=en_map(GU_ANON_LOW,n);
    if(!p || n<EN_PAGE) en_exit(85);
    say("\nRESIDENT DEMAND BEGIN\n");
    for(uint64_t at=0;at<n;at+=EN_PAGE) p[at]=0x5a;
    say("RESIDENT DEMAND READY\n");
    for(;;) __asm__ volatile("pause");
}
static void map_cold_unmapped(void) {
    if(!en_map(GU_ANON_LOW,2*EN_PAGE) ||
       !en_unmap((void *)(uintptr_t)GU_ANON_LOW,EN_PAGE)) en_exit(81);
    volatile uint8_t *mem=(volatile uint8_t *)(uintptr_t)GU_ANON_LOW;
    *mem=1;
    en_exit(82);
}
static void map_cold_nx(void) {
    if(!en_map(GU_ANON_LOW,EN_PAGE)) en_exit(83);
    void (*target)(void)=(void (*)(void))(uintptr_t)GU_ANON_LOW;
    target();
    en_exit(84);
}
/* One page at a time, mapped and returned, across the whole range: page
   tables that no longer map anything must not use up the budget. Then
   the whole budget still maps, spread one page to each 2 MiB. */
static void map_hop(const gu_startup *startup) {
    const uint64_t step=GU_NATIVE_MAP_BATCH, regions=(GU_RT_WINDOW_END-GU_ANON_LOW)/step;
    for(uint64_t i=0;i<regions;i++) {
        volatile uint8_t *p=en_map(GU_ANON_LOW+i*step,EN_PAGE);
        if(!p) { say("LAUNCH MAP HOP REFUSED AT "); number(i); say("\n"); en_exit(52); }
        p[0]=(uint8_t)i;
        if(!en_unmap((void *)(uintptr_t)(GU_ANON_LOW+i*step),EN_PAGE)) en_exit(53);
    }
    const uint64_t pages=startup->memory_bytes/EN_PAGE;
    for(uint64_t i=0;i<pages && i<regions;i++)
        if(!en_map(GU_ANON_LOW+i*step+EN_PAGE,EN_PAGE)) en_exit(54);
    if(pages<regions && en_map(GU_ANON_LOW+pages*step,EN_PAGE)) en_exit(55);
    say("LAUNCH MAP HOP OK\n");
}
/* Any page of the anonymous range maps; nothing outside it does. */
static void map_anywhere(void) {
    static const uint64_t inside[]={GU_ANON_LOW,UINT64_C(0x6f000000),UINT64_C(0x7a5ff000),
                                    GU_RT_WINDOW_END-EN_PAGE};
    static const uint64_t outside[]={GU_ANON_LOW-EN_PAGE,GU_RT_WINDOW_END,UINT64_C(0x60001000)};
    for(unsigned i=0;i<sizeof(inside)/sizeof(*inside);i++) {
        volatile uint8_t *p=en_map(inside[i],EN_PAGE);
        if(!p || p[0] || en_map(inside[i],EN_PAGE)) en_exit(47);
        p[4095]=(uint8_t)(i+1);
    }
    for(unsigned i=0;i<sizeof(outside)/sizeof(*outside);i++)
        if(en_map(outside[i],EN_PAGE)) en_exit(48);
    if(en_map(GU_RT_WINDOW_END-EN_PAGE,2*EN_PAGE)) en_exit(49);
    for(unsigned i=0;i<sizeof(inside)/sizeof(*inside);i++) {
        if(((volatile uint8_t *)(uintptr_t)inside[i])[4095]!=(uint8_t)(i+1)) en_exit(50);
        if(!en_unmap((void *)(uintptr_t)inside[i],EN_PAGE)) en_exit(51);
    }
    say("LAUNCH MAP ANYWHERE OK\n");
}
static void sibling(uint64_t index) {
    char text[24];
    gu_time t;
    size_t got=0;
    if(index>=2 || !en_clock(GU_CLOCK_MONOTONIC,&t) ||
       !en_cap_read(1,index,text,sizeof(text),&got) || got!=14-index ||
       text[0]!=(index?'r':'g')) __atomic_store_n(&thread_failed,1,__ATOMIC_RELEASE);
    else __atomic_store_n(&thread_ready[index],1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&thread_release,__ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}
static void spin_thread(uint64_t unused) {
    (void)unused;
    for(;;) __asm__ volatile("pause");
}
/* L7: vector state, counter reads, descriptor-table instructions and
   data-segment selectors as ring 3 sees them. */
static int has_avx(void) {
    /* The virtual profile (R4.2) reports OSXSAVE and AVX only when XCR0
       enables AVX state, so cpuid alone answers this, and the image stays
       within the guard's four starts. */
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    return (c&(1u<<27)) && (c&(1u<<28));
}
/* Hold a pattern in all sixteen YMM registers across a long spin, during
   which the timer moves the core to other work, and check it each round. */
static void ymm_hold(uint64_t seed) {
    if(!has_avx()) { say("LAUNCH YMM UNAVAILABLE\n"); return; }
    _Alignas(32) uint64_t want[64], got[64];
    for(unsigned i=0;i<64;i++) want[i]=(seed+i)*UINT64_C(0x9e3779b97f4a7c15);
    unsigned lost=0;
    for(unsigned round=0;round<40;round++) {
        __asm__ volatile(
            "vmovdqu 0(%0),%%ymm0\n vmovdqu 32(%0),%%ymm1\n vmovdqu 64(%0),%%ymm2\n vmovdqu 96(%0),%%ymm3\n"
            "vmovdqu 128(%0),%%ymm4\n vmovdqu 160(%0),%%ymm5\n vmovdqu 192(%0),%%ymm6\n vmovdqu 224(%0),%%ymm7\n"
            "vmovdqu 256(%0),%%ymm8\n vmovdqu 288(%0),%%ymm9\n vmovdqu 320(%0),%%ymm10\n vmovdqu 352(%0),%%ymm11\n"
            "vmovdqu 384(%0),%%ymm12\n vmovdqu 416(%0),%%ymm13\n vmovdqu 448(%0),%%ymm14\n vmovdqu 480(%0),%%ymm15\n"
            "mov $400000,%%ecx\n 1: pause\n dec %%ecx\n jnz 1b\n"
            "vmovdqu %%ymm0,0(%1)\n vmovdqu %%ymm1,32(%1)\n vmovdqu %%ymm2,64(%1)\n vmovdqu %%ymm3,96(%1)\n"
            "vmovdqu %%ymm4,128(%1)\n vmovdqu %%ymm5,160(%1)\n vmovdqu %%ymm6,192(%1)\n vmovdqu %%ymm7,224(%1)\n"
            "vmovdqu %%ymm8,256(%1)\n vmovdqu %%ymm9,288(%1)\n vmovdqu %%ymm10,320(%1)\n vmovdqu %%ymm11,352(%1)\n"
            "vmovdqu %%ymm12,384(%1)\n vmovdqu %%ymm13,416(%1)\n vmovdqu %%ymm14,448(%1)\n vmovdqu %%ymm15,480(%1)\n"
            "vzeroupper"
            ::"r"(want),"r"(got):"rcx","memory","xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","xmm6","xmm7",
              "xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15");
        for(unsigned i=0;i<64;i++) lost+=got[i]!=want[i];
    }
    say(lost?"LAUNCH YMM LOST\n":"LAUNCH YMM KEPT\n");
}
static void counter_reads(void) {
    uint64_t v[4];
    for(unsigned i=0;i<3;i++) {
        uint32_t lo,hi;
        __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
        v[i]=(uint64_t)hi<<32|lo;
    }
    uint32_t lo,hi,aux=0,a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001),"c"(0));
    if(d&(1u<<27)) __asm__ volatile("rdtscp":"=a"(lo),"=d"(hi),"=c"(aux));
    else __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi)); /* no RDTSCP on this CPU */
    v[3]=(uint64_t)hi<<32|lo;
    say("LAUNCH COUNTER");
    for(unsigned i=0;i<4;i++) { say(" "); number(v[i]); }
    say(" AUX "); number(aux); say("\n");
}
static void descriptor_read(void) {
    struct __attribute__((packed)) { uint16_t limit; uint64_t base; } d;
    __asm__ volatile("sgdt %0":"=m"(d));
    say("LAUNCH SGDT RAN\n");
}
#ifdef LAUNCH_REPLAY_RELAID
/* Replay R2's rebuilt image with another layout: the same behaviour at
   other addresses. */
__attribute__((used,noinline)) void launch_relaid_padding(void) { __asm__ volatile(".skip 12288,0x90"); }
#endif
/* Replay R0: CR4.PCE is clear, so this faults in ring 3. */
static void counter_read(void) {
    unsigned lo,hi;
    __asm__ volatile("rdpmc":"=a"(lo),"=d"(hi):"c"(0));
    say("LAUNCH RDPMC RAN\n");
}
static void spin_while(unsigned n) {
    __asm__ volatile("1: pause\n dec %0\n jnz 1b":"+r"(n)::"memory");
}
static void segment_hold(void) {
    const uint16_t selector=0x1b;
    __asm__ volatile("mov %0,%%gs; mov %0,%%es"::"r"(selector));
    for(unsigned i=0;i<20;i++) spin_while(400000);
    uint16_t gs,es;
    __asm__ volatile("mov %%gs,%0; mov %%es,%1":"=r"(gs),"=r"(es));
    say(gs==selector && es==selector?"LAUNCH SEGMENT KEPT\n":"LAUNCH SEGMENT LOST\n");
}
static void segment_read(void) {
    uint16_t ds,es,fs,gs;
    __asm__ volatile("mov %%ds,%0; mov %%es,%1; mov %%fs,%2; mov %%gs,%3":"=r"(ds),"=r"(es),"=r"(fs),"=r"(gs));
    say("LAUNCH SEGMENTS "); number(ds); say(" "); number(es); say(" "); number(fs); say(" "); number(gs); say("\n");
}
static void sibling_fault(uint64_t unused) {
    (void)unused;
    __asm__ volatile("ud2");
}
static unsigned readers_started;
static void sibling_read_mapping(uint64_t address) {
    const volatile uint8_t *p=(const volatile uint8_t *)(uintptr_t)address;
    if(*p!=0x5a) en_exit(31);
    __atomic_fetch_add(&readers_started,1,__ATOMIC_RELEASE);
    for(;;) if(*p!=0x5a) en_exit(32);
}
static _Noreturn void thread_unmap(void) {
    uint8_t *p=en_map(GU_ANON_LOW,EN_PAGE);
    require_child(p!=0);
    *p=0x5a;
    require_child(en_thread_start(sibling_read_mapping,(uintptr_t)p));
    require_child(en_thread_start(sibling_read_mapping,(uintptr_t)p));
    while(__atomic_load_n(&readers_started,__ATOMIC_ACQUIRE)<2) __asm__ volatile("pause");
    say("THREAD READERS LIVE\n");
    require_child(en_unmap(p,EN_PAGE));
    for(;;) __asm__ volatile("pause");
}
static void thread_probe(void) {
    require_child(en_thread_start(sibling,0) && en_thread_start(sibling,1));
    while(!__atomic_load_n(&thread_failed,__ATOMIC_ACQUIRE) &&
          (!__atomic_load_n(&thread_ready[0],__ATOMIC_ACQUIRE) ||
           !__atomic_load_n(&thread_ready[1],__ATOMIC_ACQUIRE))) __asm__ volatile("pause");
    require_child(!__atomic_load_n(&thread_failed,__ATOMIC_ACQUIRE) && !en_thread_start(sibling,0));
    require_child(!en_map(GU_ANON_LOW,EN_PAGE));
    __atomic_store_n(&thread_release,1,__ATOMIC_RELEASE);
    unsigned char *p;
    while(!(p=en_map(GU_ANON_LOW,EN_PAGE))) __asm__ volatile("pause");
    p[0]=0x5a;
    require_child(en_unmap(p,EN_PAGE));
    require_child(en_thread_start(sibling,0));
    say("THREAD SHARED MEMORY MAILBOX SLOTS BUDGET OK\n");
}
_Noreturn void en_entry(uint64_t record) {
    gu_startup startup;
    if(!en_startup(record,&startup)) { say("LAUNCH STARTUP REFUSED\n"); en_exit(10); }
    if(data_marker!=0x4c41554e) en_exit(11);
    const volatile uint64_t *argv=(const volatile uint64_t *)(uintptr_t)startup.argv;
    if(startup.argc==1 && argv[0] && same((const char *)(uintptr_t)argv[0],"<child>")) child_main(&startup);
    say("LAUNCH ARGS ");
    number(startup.argc);
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        say(" ");
        if(arg) { unsigned n=0; while(arg[n] && n<=GU_ARG_BYTES_MAX) ++n; en_write(arg,n); }
        else say("(null)");
    }
    say("\nLAUNCH TIME ");
    number(startup.time_ms);
    say(" MEMORY ");
    number(startup.memory_bytes);
    say("\nLAUNCH CAPS");
    {
        const volatile gu_cap *caps=(const volatile gu_cap *)(uintptr_t)startup.caps;
        for(unsigned i=0;i<startup.ncaps;i++) { say(" "); say(cap_name(caps[i].kind)); }
        if(!startup.ncaps) say(" none");
    }
    uint64_t handle=0, file=0;
    say("\nLAUNCH CLOCK ");
    if(!en_cap(&startup,GU_CAP_CLOCK,&handle)) say("DENIED");
    else {
        gu_time now;
        say(en_clock(GU_CLOCK_MONOTONIC,&now)?"OK":"DENIED");
    }
    say("\nLAUNCH INPUT ");
    say(en_cap(&startup,GU_CAP_INPUT,&handle)?"OK":"DENIED");
    say("\nLAUNCH RANDOM ");
    if(!en_cap(&startup,GU_CAP_RANDOM,&handle)) say("DENIED");
    else {
        unsigned char bytes[8];
        say(en_random(bytes,sizeof(bytes))?"OK":"DENIED");
    }
    if(en_cap(&startup,GU_CAP_FILE_READ,&file)) probe_file(file);
    else say("\nLAUNCH FILE DENIED");
    /* The dir-* modes need the grant untouched, so they skip the probe. */
    int dir_mode=0;
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        if(arg && arg[0]=='d' && arg[1]=='i' && arg[2]=='r' && arg[3]=='-') dir_mode=1;
    }
    if(!en_cap(&startup,GU_CAP_DIR_READ,&dir_handle)) say("\nLAUNCH DIR DENIED");
    else if(!dir_mode) probe_dir(dir_handle);
    unsigned status=startup.argc<255?(unsigned)startup.argc:255;
    for(unsigned i=0;i<startup.argc;i++) {
        const char *arg=(const char *)(uintptr_t)argv[i];
        if(!arg) continue;
        if(same(arg,"process-tree")) process_probe();
        if(same(arg,"which-cpu")) {
            say("LAUNCH LOCAL APIC "); number(local_apic()); say("\n");
        }
        if(same(arg,"subpool")) {
            gu_spawn_request q={1,400,0,GU_CAP_CONSOLE,{0,0},6,2,0};
            require_child(!en_spawn(&q));
            q.dedicated_subset=8;
            require_child(!en_spawn(&q));
            q.dedicated_subset=4;
            const gu_child_status c=collect(en_spawn(&q));
            require_child(c.reason==GU_CHILD_EXIT && c.status==23);
            say("SUBPOOL EXCESS REFUSED CHILD EXIT OK\n");
        }
        if(same(arg,"revoke-test")) {
            char data[20];
            size_t got=0;
            require_child(en_cap_read(1,0,data,sizeof(data),&got));
            say("FILE BEFORE LIVE REVOKE\n");
            while(en_cap_read(1,0,data,sizeof(data),&got))
                for(volatile unsigned j=0;j<4000;j++) __asm__ volatile("pause");
            say("FILE REFUSED AFTER LIVE REVOKE\n");
        }
        if(same(arg,"quota-subpool")) {
            gu_spawn_request q={1,600,0,0,{0,0},0,0,600};
            require_child(!en_spawn(&q));
            q.quota_subset=200;
            const gu_child_status c=collect(en_spawn(&q));
            require_child(c.reason==GU_CHILD_EXIT && c.status==23);
            say("SUBPOOL QUOTA EXCESS REFUSED CHILD EXIT OK\n");
        }
        if(same(arg,"replay-calls")) replay_calls();
        if(same(arg,"replay-break-register")) replay_break(1);
        if(same(arg,"replay-break-memory")) replay_break(2);
        if(same(arg,"replay-break-vector")) replay_break(3);
        if(same(arg,"local-calls")) {
            for(unsigned j=0;j<20;j++) {
                gu_time t;
                require_child(en_clock(GU_CLOCK_MONOTONIC,&t));
                require_child(en_call(GU_VM_QUERY,(uintptr_t)&en_entry,1,GU_PERM_EXEC));
            }
            say("LAUNCH LOCAL FAST CALLS OK\n");
        }
        if(same(arg,"ymm-a")) ymm_hold(1);
        if(same(arg,"ymm-b")) ymm_hold(UINT64_C(0x5000));
        if(same(arg,"counter")) counter_reads();
        if(same(arg,"sgdt")) descriptor_read();
        if(same(arg,"rdpmc")) counter_read();
        if(same(arg,"page-fault")) {
            /* Replay R2: a fault with an address, at a page nothing maps. */
            *(volatile uint64_t *)(uintptr_t)0x5000=1;
            say("LAUNCH PAGE FAULT MISSED\n");
        }
        if(same(arg,"long-loop")) {
            /* Replay R2: more calls than one request window (16384); a
               resident launch is not held to that window. */
            gu_time t;
            for(unsigned j=0;j<18000;j++) require_child(en_clock(GU_CLOCK_MONOTONIC,&t));
            say("LAUNCH LONG LOOP DONE\n");
        }
        if(same(arg,"call-loop")) {
            /* Replay R1: enough calls to fill a small recording. */
            gu_time t;
            for(unsigned j=0;j<1000;j++) require_child(en_clock(GU_CLOCK_MONOTONIC,&t));
            say("LAUNCH CALL LOOP DONE\n");
        }
        if(same(arg,"leak")) {
            /* The replay gate's deliberate leak (test builds): an answer
               replay does not serve, printed and kept. */
            const uint64_t t=en_call(99,0,0,0); /* GU_TEST_LEAK, guest/launch.h */
            say("LAUNCH LEAK "); number((unsigned)(t>>8)); say("\n");
        }
        if(same(arg,"unassigned")) {
            /* Replay R1: a call number nothing answers is still recorded. */
            const uint64_t r=en_call(200,1,2,3);
            say(r?"LAUNCH UNASSIGNED ANSWERED\n":"LAUNCH UNASSIGNED REFUSED\n");
        }
        if(same(arg,"segment-hold")) segment_hold();
        if(same(arg,"segment-read")) segment_read();
        if(same(arg,"thread-number")) {
            const uint64_t n=en_thread_start(spin_thread,0);
            say("LAUNCH THREAD NUMBER "); number(n); say("\n");
        }
        if(same(arg,"capacity-threads")) {
            for(unsigned k=0;k<GU_EXTRA_THREADS;k++) require_child(en_thread_start(spin_thread,k));
            require_child(!en_thread_start(spin_thread,GU_EXTRA_THREADS));
            say("CAPACITY SIX THREADS OK\n");
        }
        if(same(arg,"capacity-children")) {
            uint64_t children[8];
            const gu_spawn_request q={1,1300,0,GU_CAP_RANDOM,{0,0},0,0,0};
            for(unsigned k=0;k<8;k++) {
                children[k]=en_spawn(&q);
                require_child(children[k]!=0);
            }
            require_child(!en_spawn(&q));
            for(unsigned k=0;k<8;k++) require_child(en_child_end(children[k]));
            say("CAPACITY EIGHT CHILDREN OK\n");
        }
        if(same(arg,"write-replace")) write_replace(&startup);
        if(same(arg,"write-at")) write_at(&startup,7);
        if(same(arg,"write-at-shifted")) write_at(&startup,8);
        if(same(arg,"write-at-boundary")) write_at(&startup,4095);
        if(same(arg,"dir-pin")) dir_pin();
        if(same(arg,"dir-stale")) dir_stale();
        if(same(arg,"dir-limit")) dir_limit();
        if(same(arg,"dir-revoke")) dir_revoke();
        if(same(arg,"dir-revoke-child")) dir_revoke_child();
        if(same(arg,"thread-test")) thread_probe();
        if(same(arg,"map-big")) map_big(&startup);
        if(same(arg,"map-replay")) {
            /* Replay R2: a map refused over budget, then 2 MiB mapped and
               written. */
            require_child(!en_map(GU_ANON_LOW,2*startup.memory_bytes));
            volatile uint8_t *p=en_map(GU_ANON_LOW,GU_NATIVE_MAP_BATCH);
            require_child(p!=0);
            for(uint64_t at=0;at<GU_NATIVE_MAP_BATCH;at+=EN_PAGE) p[at]=(uint8_t)(at>>12);
            require_child(en_unmap((void *)(uintptr_t)p,GU_NATIVE_MAP_BATCH));
            say("LAUNCH MAP REPLAY OK\n");
        }
        if(same(arg,"map-anywhere")) map_anywhere();
        if(same(arg,"map-hop")) map_hop(&startup);
        if(same(arg,"map-reserve")) map_reserve(&startup,0);
        if(same(arg,"map-hold")) map_reserve(&startup,1);
        if(same(arg,"map-fill-to-oom")) map_reserve(&startup,2);
        if(same(arg,"resident-touch")) resident_touch(&startup);
        if(same(arg,"map-cold-unmapped")) map_cold_unmapped();
        if(same(arg,"map-cold-nx")) map_cold_nx();
#ifdef LAUNCH_STATICS_BYTES
        if(same(arg,"statics")) statics_probe();
        if(same(arg,"statics-sparse")) statics_sparse();
#endif
        if(same(arg,"thread-unmap")) thread_unmap();
        if(same(arg,"thread-fault")) {
            require_child(en_thread_start(sibling_fault,0));
            for(;;) __asm__ volatile("pause");
        }
        if(same(arg,"parent-exit")) {
            const gu_spawn_request child={1,900,2*1024*1024,GU_CAP_SPAWN|GU_CAP_RANDOM,{1,0},0,0,0};
            gu_child_status result={0,0,0};
            const uint64_t token=en_spawn(&child);
            require_child(token && en_child_wait(token,30,&result)==GU_CHILD_PENDING);
            say("PROCESS PARENT EXITS WITH DESCENDANTS\n");
        }
        if(same(arg,"user-gs")) {
            __asm__ volatile("xor %%eax,%%eax; movw %%ax,%%gs":::"rax");
            say("LAUNCH USER GS TRAP OK\n");
        }
        if(same(arg,"fault")) __asm__ volatile("ud2");
        if(same(arg,"spin")) {
            say("\n");
            for(;;) __asm__ volatile("pause");
        }
        if(same(arg,"input-oom")) {
            /* The budget covers the whole run: reading a line must not
               refresh it, unlike the embedded runtime's per-input work. */
            uint64_t mapped=0;
            while(mapped<=GU_LAUNCH_MEMORY_MAX/EN_PAGE &&
                  en_map(GU_ANON_LOW+mapped*EN_PAGE,EN_PAGE)) ++mapped;
            char line[GU_LINE_BYTES];
            (void)en_line(line,GU_PROMPT_C);
            say("\nLAUNCH BUDGET AFTER INPUT ");
            say(en_map(GU_ANON_LOW+mapped*EN_PAGE,EN_PAGE)?"REFRESHED":"KEPT");
        }
        if(same(arg,"oom")) {
            /* Map until the budget refuses, then keep running: a refused
               map is an ordinary failure, not the end of the program. */
            uint64_t mapped=0;
            while(mapped<=GU_LAUNCH_MEMORY_MAX/EN_PAGE &&
                  en_map(GU_ANON_LOW+mapped*EN_PAGE,EN_PAGE)) ++mapped;
            say("\nLAUNCH OOM MAPPED ");
            number(mapped);
            say(" THEN REFUSED");
            /* The budget is live memory: an unmap makes room again. */
            if(mapped) {
                const uint64_t last=GU_ANON_LOW+(mapped-1)*EN_PAGE;
                en_unmap((void *)(uintptr_t)last,EN_PAGE);
                say(en_map(last,EN_PAGE)?" REFUND OK":" REFUND REFUSED");
            }
            status=7;
        }
        if(same(arg,"restart-probe")) {
            const uint64_t count=en_call(GU_JOB_START,0,0,0);
            say("\nJOB START COUNT ");
            if(count==GU_JOB_NOT_KEPT) say("not-kept");
            else number(count);
            say("\n");
            if(!startup.time_ms)
                for(;;) (void)en_call(GU_BUDGET,0,0,0);
        }
        if(same(arg,"resident-loop")) {
            unsigned char *p=en_map(GU_ANON_LOW,EN_PAGE);
            if(!p || en_map(GU_ANON_LOW+EN_PAGE,EN_PAGE)) en_exit(11);
            p[0]=71;
            say("\nRESIDENT MEMORY LIMIT OK\n");
            for(;;) {
                if(!en_call(GU_VM_QUERY,GU_ANON_LOW,1,GU_PERM_WRITE) ||
                   *(volatile unsigned char *)p!=71) en_exit(11);
            }
        }
        if(same(arg,"force-clock")) {
            gu_time now;
            /* Call first: the resident logs a denial on its own line. */
            const int ok=en_clock(GU_CLOCK_MONOTONIC,&now);
            say("\nLAUNCH FORCE CLOCK ");
            say(ok?"ALLOWED":"REFUSED");
        }
        if(same(arg,"force-input")) {
            char line[GU_LINE_BYTES];
            const int ok=en_line(line,GU_PROMPT_C)>=0;
            say("\nLAUNCH FORCE INPUT ");
            say(ok?"ALLOWED":"REFUSED");
        }
        if(same(arg,"force-key")) {
            const int ok=en_key_capture(1);
            say("\nLAUNCH FORCE KEY ");
            say(ok?"ALLOWED":"REFUSED");
        }
        if(same(arg,"force-publish")) {
            /* Only the controller publishes; a launch has no draft to offer. */
            const int ok=en_call(GU_PUBLISH,0,0,0)!=0;
            say("\nLAUNCH FORCE PUBLISH ");
            say(ok?"ALLOWED":"REFUSED");
        }
        if(same(arg,"output-flood")) {
            /* More output than one period's share (72 KiB) with no input:
               a launch waits for the next period instead of ending. */
            static char flood[1024];
            for(unsigned i=0;i<sizeof(flood);i++) flood[i]=i%64==63?'\n':'.';
            unsigned failed=0;
            for(unsigned i=0;i<100;i++) failed+=!en_write(flood,sizeof(flood));
            say(failed?"LAUNCH OUTPUT FLOOD LOST\n":"LAUNCH OUTPUT FLOOD DONE\n");
        }
        if(same(arg,"publish-flood")) {
            /* A refused publish is not input and renews nothing; 100 KiB
               written around refusals is paced by the output rate. */
            static char row[1024];
            for(unsigned i=0;i<sizeof(row);i++) row[i]=i%64==63?'\n':'.';
            for(unsigned i=0;i<100;i++) {
                (void)en_write(row,sizeof(row));
                (void)en_call(GU_PUBLISH,0,0,0);
            }
            say("LAUNCH PUBLISH FLOOD PACED\n");
        }
        if(same(arg,"force-storage")) {
            ei_request q;
            ei_reply r;
            unsigned char *q_bytes=(unsigned char *)&q;
            for(size_t j=0;j<sizeof(q);j++) q_bytes[j]=0;
            q.op=EI_STAT;
            const char *path="/work/native.elf";
            for(unsigned j=0;j<EI_PATH && path[j];j++) q.path[j]=path[j];
            const int denied=en_storage(&q,&r) && r.rc==11;
            say("\nLAUNCH FORCE STORAGE ");
            say(denied?"DENIED":"UNEXPECTED");
        }
    }
    probe_memory();
    say("\nLAUNCH EXIT ");
    number(status);
    say("\n");
    en_exit(status);
}
