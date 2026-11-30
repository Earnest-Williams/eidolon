#ifdef EID_GUEST_LUAU
#include "eid_package_limits.h"
#endif
#include "eid_ipc.h"
#include "../src/efs_service.h"
#include "lua.h"
#include "lualib.h"
#include "luacode.h"
#ifdef EID_GUEST_LUAU
#include "../guest/guest_abi.h"
#if EIDOLON_RT_PROBE
#include "../guest/personality_probe.h"
#endif
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
const char* storage_error(int rc) {
    return rc==ES_PATH?"PATH (invalid path; printable ASCII only)":eid_error(rc);
}
constexpr size_t vm_limit=32u<<20, output_limit=64u<<10;
struct Worker {
    int peer;
    size_t allocated=0,output=0;
    int64_t deadline=0;
    bool stopped=false;
#ifdef EID_GUEST_LUAU
    unsigned polls=0,module_depth=0;
    bool timedout=false,health=false;
#endif
};
#ifdef EID_GUEST_LUAU
gu_mail* const mailbox=reinterpret_cast<gu_mail*>(GU_MAIL);
uint64_t guest_call(uint64_t op,uint64_t arg=0) {
    __asm__ volatile("int $0x80" : "+a"(op) : "D"(arg) : "memory","cc");
    return op;
}
#else
int64_t now_ms() {
    timespec t{};
    return clock_gettime(CLOCK_MONOTONIC,&t)?0:int64_t(t.tv_sec)*1000+t.tv_nsec/1000000;
}
#endif
Worker& worker(lua_State* L) { return *static_cast<Worker*>(lua_callbacks(L)->userdata); }
void* allocate(void* u,void* p,size_t old,size_t n) {
    auto& w=*static_cast<Worker*>(u);
    if(!p) old=0;
    size_t used=w.allocated-old;
    if(!n) { std::free(p); w.allocated=used; return nullptr; }
    if(n>vm_limit-used) return nullptr;
    void* result=std::realloc(p,n);
    if(result) w.allocated=used+n;
    return result;
}
void interrupt(lua_State* L,int gc) {
    if(gc>=0) return;
    auto& w=worker(L);
#ifdef EID_GUEST_LUAU
    if((++w.polls&4095u)==0 && guest_call(GU_BUDGET)<=GU_SOFT_TICKS) {
        w.timedout=true;
        luaL_error(L,"execution deadline exceeded");
    }
#else
    if(w.deadline && now_ms()>=w.deadline) {
        w.stopped=true;
        luaL_error(L,"execution deadline exceeded");
    }
#endif
}
bool emit(Worker& w,FILE* f,const char* s,size_t n) {
    constexpr char hex[]="0123456789abcdef";
    for(size_t i=0;i<n;i++) {
        unsigned char c=s[i];
        if(c=='\n' || c=='\t' || (c>=32 && c<127)) {
            if(w.output>=output_limit) return false;
            if(std::fputc(c,f)==EOF) return !(w.stopped=true);
            ++w.output;
        } else {
            const char escaped[]={'\\','x',hex[c>>4],hex[c&15]};
            if(w.output>output_limit-4) return false;
            if(std::fwrite(escaped,1,4,f)!=4) return !(w.stopped=true);
            w.output+=4;
        }
    }
    return true;
}
bool say(Worker& w,FILE* f,const char* text) { return emit(w,f,text,std::strlen(text)); }
bool render(lua_State* L,int i,FILE* f,unsigned depth=0) {
    Worker& w=worker(L);
    i=lua_absindex(L,i);
    switch(lua_type(L,i)) {
    case LUA_TNIL: return say(w,f,"nil");
    case LUA_TBOOLEAN: return say(w,f,lua_toboolean(L,i)?"true":"false");
    case LUA_TNUMBER: {
        char value[64];
        int n=std::snprintf(value,sizeof(value),"%.17g",lua_tonumber(L,i));
        return n>0 && emit(w,f,value,size_t(n));
    }
    case LUA_TSTRING: {
        size_t n;
        const char* s=lua_tolstring(L,i,&n);
        return emit(w,f,s,n);
    }
    case LUA_TTABLE: {
        if(depth>=2 || !lua_checkstack(L,3)) return say(w,f,"{...}");
        if(!say(w,f,"{")) return false;
        lua_pushnil(L);
        unsigned seen=0;
        while(lua_next(L,i)) {
            bool ok=seen<8
                ? (!seen || say(w,f,", ")) && render(L,-2,f,depth+1) &&
                    say(w,f,"=") && render(L,-1,f,depth+1)
                : say(w,f,", ...");
            lua_pop(L,1);
            if(!ok || seen++==8) { lua_pop(L,1); if(!ok) return false; break; }
        }
        return say(w,f,"}");
    }
    default: return say(w,f,lua_typename(L,lua_type(L,i)));
    }
}
bool output(lua_State* L) {
    auto& w=worker(L);
    for(int i=1;i<=lua_gettop(L);i++)
        if((i>1 && !say(w,stdout,"\t")) || !render(L,i,stdout)) return false;
    if(!say(w,stdout,"\n")) return false;
#ifdef EID_GUEST_LUAU
    return true; /* stdout is flushed at the command boundary, not each print */
#else
    return !std::fflush(stdout);
#endif
}
int print(lua_State* L) {
    if(!output(L)) {
#ifdef EID_GUEST_LUAU
        if(worker(L).health)
#endif
            worker(L).stopped=true;
        luaL_error(L,"output budget exceeded or unavailable");
    }
    return 0;
}
void pathname(lua_State* L,ei_request& q) {
    size_t n=0;
    const char* p=luaL_checklstring(L,1,&n);
    if(!n || n>=sizeof(q.path) || std::memchr(p,0,n)) luaL_error(L,"fs: PATH");
    std::memcpy(q.path,p,n);
}
uint64_t integer(lua_State* L,int index,uint64_t fallback,uint64_t max) {
    if(lua_isnoneornil(L,index)) return fallback;
    double n=luaL_checknumber(L,index);
    if(!std::isfinite(n) || n<0 || n>double(max) || std::trunc(n)!=n)
        luaL_error(L,"fs: expected bounded nonnegative integer");
    return uint64_t(n);
}
bool exchange(Worker& w,const ei_request& q,ei_reply& a) {
#ifdef EID_GUEST_LUAU
    (void)w;
    std::memcpy(&mailbox->q,&q,sizeof(q));
    if(guest_call(GU_SERVICE)) return false;
    std::memcpy(&a,&mailbox->a,sizeof(a));
    return a.n<=EI_DATA;
#else
    return send(w.peer,&q,sizeof(q),MSG_NOSIGNAL)==ssize_t(sizeof(q)) &&
           recv(w.peer,&a,sizeof(a),MSG_TRUNC)==ssize_t(sizeof(a)) && a.n<=EI_DATA;
#endif
}
ei_reply call(lua_State* L,const ei_request& q,const char* op) {
    auto& w=worker(L);
    ei_reply a{};
    if(!exchange(w,q,a)) {
        w.stopped=true;
        luaL_error(L,"fs: controller connection lost");
    }
    if(a.rc) luaL_error(L,"fs.%s: %s",op,storage_error(a.rc));
    return a;
}
int begin(lua_State* L) { ei_request q{}; q.op=EI_BEGIN; call(L,q,"begin"); return 0; }
int seal(lua_State* L) { ei_request q{}; q.op=EI_SEAL; call(L,q,"seal"); return 0; }
int discard(lua_State* L) { ei_request q{}; q.op=EI_DISCARD; call(L,q,"discard"); return 0; }
int generation(lua_State* L) {
    ei_request q{}; q.op=EI_GENERATION; auto a=call(L,q,"generation");
    char value[24];
    auto n=std::snprintf(value,sizeof(value),"%llu",static_cast<unsigned long long>(a.value));
    lua_pushlstring(L,value,size_t(n)); return 1;
}
int mkdir(lua_State* L) {
    ei_request q{}; q.op=EI_MKDIR; pathname(L,q); call(L,q,"mkdir"); return 0;
}
// Stat replies from a timed volume carry created and modified UTC
// nanoseconds; expose known ones as Unix seconds.
static void stat_times(lua_State* L,const ei_reply& a) {
    if(a.n!=16) return;
    const char* names[2]={"created","modified"};
    for(unsigned k=0;k<2;k++) {
        uint64_t ns=0;
        for(unsigned i=0;i<8;i++) ns|=uint64_t(a.bytes[8*k+i])<<(8*i);
        if(ns) { lua_pushnumber(L,double(ns)*1e-9); lua_setfield(L,-2,names[k]); }
    }
}
int stat(lua_State* L) {
    ei_request q{}; q.op=EI_STAT; pathname(L,q);
    auto a=call(L,q,"stat");
    lua_createtable(L,0,4);
    lua_pushstring(L,a.kind==2?"directory":"file"); lua_setfield(L,-2,"kind");
    lua_pushnumber(L,double(a.value)); lua_setfield(L,-2,"size");
    stat_times(L,a);
    return 1;
}
int read(lua_State* L) {
    ei_request q{}; q.op=EI_READ; pathname(L,q);
    q.offset=integer(L,2,0,uint64_t(UINT32_MAX)*4096);
    q.n=unsigned(integer(L,3,EI_DATA,EI_DATA));
    auto a=call(L,q,"read");
    lua_pushlstring(L,reinterpret_cast<const char*>(a.bytes),a.n);
    return 1;
}
int write(lua_State* L) {
    ei_request q{}; q.op=EI_WRITE; pathname(L,q);
    size_t n=0;
    const char* p=luaL_checklstring(L,2,&n);
    if(n>sizeof(q.bytes)) luaL_error(L,"fs.write: maximum write is 4096 bytes");
    q.n=unsigned(n); std::memcpy(q.bytes,p,n);
    call(L,q,"write"); return 0;
}
int write_at(lua_State* L) {
    ei_request q{}; q.op=EI_WRITE_AT; pathname(L,q);
    q.offset=integer(L,2,0,uint64_t(UINT32_MAX)*4096);
    size_t n=0;
    const char* p=luaL_checklstring(L,3,&n);
    if(n>sizeof(q.bytes)) luaL_error(L,"fs.write_at: maximum chunk is 4096 bytes");
    q.n=unsigned(n); std::memcpy(q.bytes,p,n);
    call(L,q,"write_at"); return 0;
}
#ifdef EID_GUEST_LUAU
bool package_exchange(lua_State* L,const ei_request& q,ei_reply& r) {
    auto& w=worker(L);
    if(exchange(w,q,r)) return true;
    w.stopped=true;
    return false;
}
unsigned& package_depth(lua_State* L) { return worker(L).module_depth; }
#include "eid_luau_packages.inl"
#endif
void bind(lua_State* L) {
    luaL_openlibs(L);
    for(const char* name: {"os","io","debug","package","require","dofile","loadfile","loadstring",
                           "getfenv","setfenv","collectgarbage","newproxy","_G"}) {
        lua_pushnil(L); lua_setglobal(L,name);
    }
    lua_pushcfunction(L,print,"print"); lua_setglobal(L,"print");
#ifdef EID_GUEST_LUAU
    install_package_loader(L);
    if(!worker(L).health)
#endif
    {
        static const luaL_Reg functions[]={
            {"begin",begin},{"seal",seal},{"discard",discard},{"generation",generation},
            {"mkdir",mkdir},{"stat",stat},{"read",read},{"write",write},{"write_at",write_at},{nullptr,nullptr}
        };
        luaL_register(L,"fs",functions);
        lua_pop(L,1);
    }
    luaL_sandbox(L);
}
using HeapText=std::unique_ptr<char,decltype(&std::free)>;
HeapText text_buffer(size_t n) { return HeapText(static_cast<char*>(std::malloc(n?n:1)),std::free); }
/* 2 means the pinned compiler expected another token at the current EOF. */
int evaluate(lua_State* L,const char* src,size_t n,bool expr,bool allow_more=false) {
    auto& w=worker(L);
    if(w.stopped) return 1;
    if(n>EI_SOURCE || std::memchr(src,0,n)) {
        std::fputs("eid: expected NUL-free Luau source, at most 64 KiB\n",stderr);
        return 1;
    }
    size_t size=0;
    char* bc=nullptr;
    if(expr) {
        auto prefixed=text_buffer(n+7);
        if(!prefixed) { std::fputs("eid: not enough memory for source\n",stderr); return 1; }
        std::memcpy(prefixed.get(),"return ",7);
        std::memcpy(prefixed.get()+7,src,n);
        bc=luau_compile(prefixed.get(),n+7,nullptr,&size);
        if(bc && (!size || !bc[0])) { std::free(bc); bc=nullptr; }
    }
    if(!bc) bc=luau_compile(src,n,nullptr,&size);
    if(!bc) { std::fputs("eid: compiler failed\n",stderr); return 1; }
    if(allow_more && size>1 && !bc[0] &&
       std::string_view(bc+1,size-1).find("got <eof>")!=std::string_view::npos) {
        std::free(bc); return 2;
    }
    int rc=luau_load(L,"=eid",bc,size,0); std::free(bc);
    if(!rc) {
#ifndef EID_GUEST_LUAU
        w.deadline=now_ms()+1500;
#else
        w.polls=0; w.timedout=false;
#endif
        rc=lua_pcall(L,0,LUA_MULTRET,0);
        w.deadline=0;
    }
    bool failed=rc!=0;
    if(rc) {
#ifdef EID_GUEST_LUAU
        std::fflush(stdout);
        const size_t used=w.output;
        w.output=output_limit-768; /* a separate, short diagnostic reserve */
#endif
        say(w,stderr,"eid: "); render(L,-1,stderr); std::fputc('\n',stderr);
#ifdef EID_GUEST_LUAU
        w.output=used;
#endif
    } else if(lua_gettop(L) && !output(L)) {
        std::fputs("eid: output budget exceeded or unavailable\n",stderr); failed=true;
    }
#ifdef EID_GUEST_LUAU
    if(w.timedout && !rc) { std::fputs("eid: execution deadline exceeded\n",stderr); failed=true; }
#endif
    lua_settop(L,0);
    return failed || w.stopped;
}

#ifdef EID_GUEST_LUAU
int health_check(lua_State* L,const gu_health& check) {
    auto& w=worker(L);
    lua_getglobal(L,"require");
    lua_pushstring(L,check.package);
    int rc=lua_pcall(L,1,0,0);
    if(!rc && check.expression[0] && !w.timedout) {
        char source[GU_LINE_BYTES+9];
        const int n=std::snprintf(source,sizeof(source),"return (%s\n)",check.expression);
        if(n<0 || size_t(n)>=sizeof(source)) return 1;
        size_t bytes=0;
        char* compiled=luau_compile(source,size_t(n),nullptr,&bytes);
        if(!compiled) return 1;
        rc=luau_load(L,"=health",compiled,bytes,0);
        std::free(compiled);
        if(!rc) rc=lua_pcall(L,0,1,0);
        if(!rc && (lua_type(L,-1)!=LUA_TBOOLEAN || !lua_toboolean(L,-1))) {
            std::fputs("eid health: check did not return true\n",stderr);
            return 1;
        }
    }
    if(w.timedout) std::fputs("eid health: execution deadline exceeded\n",stderr);
    else if(rc) {
        std::fflush(stdout);
        w.output=output_limit-768;
        say(w,stderr,"eid health: "); render(L,-1,stderr); std::fputc('\n',stderr);
    }
    return rc || w.timedout || w.stopped;
}
int run_stored(lua_State*,const char*);
int repl(lua_State* L) {
    auto& w=worker(L);
    auto pending=text_buffer(EI_SOURCE);
    if(!pending) return 1;
    size_t length=0;
    bool failed=false;
    std::setvbuf(stdout,nullptr,_IOFBF,0);
    std::setvbuf(stderr,nullptr,_IOLBF,0);
    std::puts("EIDOLON_LUAU_READY native userspace");
    for(;;) {
        std::fflush(stdout);
        const auto n=guest_call(GU_LINE,length?GU_PROMPT_CONTINUE:GU_PROMPT_GLIBC);
        w.output=0; w.timedout=false;
        if(n>=GU_LINE_BYTES) {
            if(n==GU_LINE_BYTES) std::puts("line too long");
            length=0; failed=true; continue;
        }
        const char* line=reinterpret_cast<const char*>(mailbox->q.bytes);
        if(!std::strcmp(line,":cancel")) { length=0; continue; }
        if(!std::strcmp(line,":quit")) return length || failed || w.stopped;
#if EIDOLON_RT_PROBE
        if(!std::strcmp(line,":fault-probe")) __asm__ volatile("ud2");
        if(!std::strcmp(line,":event-probe")) guest_call(GU_EVENT_DONE);
#endif
        if(!length && !std::strcmp(line,":help")) {
            std::puts(":run PATH | :cancel | :quit | fs.begin, read, stat, mkdir, write, write_at, seal, discard, generation");
        } else if(!length && !std::strncmp(line,":run ",5)) {
            if(run_stored(L,line+5)) failed=true;
        } else if(n || length) {
            if(n+1>EI_SOURCE-length) {
                std::fputs("eid: pending source exceeds 64 KiB\n",stderr); length=0; failed=true; continue;
            }
            std::memcpy(pending.get()+length,line,size_t(n));
            length+=n;
            int rc=evaluate(L,pending.get(),length,true,true);
            if(rc==2) pending.get()[length++]='\n';
            else { length=0; if(rc) failed=true; }
        }
        if(w.stopped) return 1;
    }
}

#else
int repl(lua_State* L) {
    auto& w=worker(L);
    char line[EI_SOURCE+2];
    bool failed=false;
    const bool tty=isatty(STDIN_FILENO);
    while(!w.stopped) {
        if(tty) { std::fputs("eid> ",stdout); if(std::fflush(stdout)) return 1; }
        size_t n=0;
        int c;
        while((c=std::getchar())!=EOF && c!='\n') {
            if(n==EI_SOURCE) { std::fputs("eid: input line exceeds 64 KiB\n",stderr); return 1; }
            line[n++]=char(c);
        }
        if(c==EOF && !n) break;
        if(n && line[n-1]=='\r') --n;
        line[n]=0;
        if(n==5 && !std::memcmp(line,":quit",5)) break;
        if(n==5 && !std::memcmp(line,":help",5)) {
            if(!say(w,stdout,":quit | fs.begin, read, stat, mkdir, write, seal, discard, generation\n")) break;
            continue;
        }
        if(n && evaluate(L,line,n,true)) failed=true;
    }
    return failed || w.stopped || std::ferror(stdin);
}
#endif
int run_stored(lua_State* L,const char* path) {
    auto& w=worker(L);
    ei_request q{};
    ei_reply a{};
    const size_t length=std::strlen(path);
    if(!length || length>=sizeof(q.path)) { std::fputs("eid: invalid stored script path\n",stderr); return 1; }
    std::memcpy(q.path,path,length);
    q.op=EI_PUBLISHED_STAT;
    if(!exchange(w,q,a)) { std::fputs("eid: controller connection lost\n",stderr); return 1; }
    if(a.rc || a.kind!=1 || a.value>EI_SOURCE) {
        const char* reason=a.rc?storage_error(a.rc):a.kind!=1?"KIND":"LIMIT";
        std::fprintf(stderr,"eid: stored script: %s\n",reason);
        return 1;
    }
    const size_t size=a.value;
    auto src=text_buffer(size);
    if(!src) { std::fputs("eid: not enough memory for stored source\n",stderr); return 1; }
    q.op=EI_PUBLISHED_READ;
    for(size_t at=0;at<size;at+=q.n) {
        q.offset=at;
        q.n=unsigned(size-at>EI_DATA?size_t(EI_DATA):size-at);
        if(!exchange(w,q,a) || a.rc || a.n!=q.n) {
            std::fputs("eid: failed to read complete stored script\n",stderr); return 1;
        }
        std::memcpy(src.get()+at,a.bytes,q.n);
    }
    return evaluate(L,src.get(),size,false);
}
int run_file(lua_State* L,const char* file) {
    int fd=open(file,O_RDONLY|O_CLOEXEC|O_NONBLOCK);
    if(fd<0) { std::perror("eid: script"); return 1; }
    struct stat st{};
    if(fstat(fd,&st) || !S_ISREG(st.st_mode)) {
        close(fd); std::fputs("eid: script must be a regular file\n",stderr); return 1;
    }
    char src[EI_SOURCE+1];
    size_t n=0;
    while(n<sizeof(src)) {
        ssize_t got=::read(fd,src+n,sizeof(src)-n);
        if(got<0) { std::perror("eid: reading script"); close(fd); return 1; }
        if(!got) break;
        n+=size_t(got);
    }
    close(fd);
    return evaluate(L,src,n,false);
}
}
extern "C" int eid_luau(int peer,const char* mode,const char* value) {
    Worker w{peer};
#ifdef EID_GUEST_LUAU
    gu_health check{};
    w.health=guest_call(GU_HEALTH_INIT)==1;
    if(w.health) std::memcpy(&check,&mailbox->health,sizeof(check));
#endif
    lua_State* main=lua_newstate(allocate,&w);
    if(!main) return 1;
    lua_callbacks(main)->userdata=&w;
    lua_callbacks(main)->interrupt=interrupt;
    bind(main);
    lua_State* L=lua_newthread(main);
    luaL_sandboxthread(L);
    lua_setsafeenv(L,LUA_GLOBALSINDEX,false); /* REPL globals are mutable across chunks. */
    int rc=
#ifdef EID_GUEST_LUAU
        w.health?health_check(L,check):
#endif
        !value?repl(L):!std::strcmp(mode,"run")?run_file(L,value):
        !std::strcmp(mode,"runfs")?run_stored(L,value):evaluate(L,value,std::strlen(value),true);
    lua_close(main);
    return rc;
}

#ifdef EID_GUEST_LUAU
extern "C" const char *eid_error(int rc) {
    constexpr const char *names[]={"OK","IO","FORMAT","PATH","MISSING","EXISTS","KIND",
                                    "LIMIT","STATE","STOP","UNSUPPORTED","DENIED","STALE","PINNED"};
    return rc>=0 && rc<int(sizeof(names)/sizeof(names[0]))?names[rc]:"UNKNOWN";
}
int main() {
#if EIDOLON_RT_PROBE
    if(!probe_personality()) { std::puts("EIDOLON_PERSONALITY_PROBE FAIL"); return 1; }
#endif
    return eid_luau(0,"repl",nullptr);
}
#endif
