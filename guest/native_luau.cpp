// Native ring-3 Luau fixture runner and source shell.
#include "native_user.h"
#include "lua.h"
#include "lualib.h"
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <new>
#ifdef EID_NATIVE_SOURCE
#include "luacode.h"
#include "conversation.h"
#include "../src/efs_service.h"
#include "editor-source.h"
#include "../shell/eid_package_limits.h"
#include <cstdlib>
#include <exception>
#endif

extern "C" const char nl_good[], nl_good_end[], nl_fail[], nl_fail_end[], nl_spin[], nl_spin_end[], nl_oom[], nl_oom_end[];
using initializer=void (*)();
extern "C" initializer __native_init_start[], __native_init_end[];
namespace {
constexpr size_t capacity=GU_NATIVE_VM_BYTES;
struct alignas(16) Block { Block* prev; Block* next; size_t size; bool free; };
static Block* first;
#ifdef EID_NATIVE_SOURCE
constexpr size_t compiler_capacity=GU_NATIVE_CC_BYTES;
static Block* compiler_first;
#endif
static uint64_t first_tsc;

#ifdef EID_NATIVE_DEMAND
constexpr size_t granule=64u*1024;
struct Backing { uintptr_t base; size_t limit,bytes,peak; };
static Backing vm_pages{GU_ANON_LOW,capacity,0,0},
               cc_pages{GU_ANON_HIGH,compiler_capacity,0,0};
static_assert(!(capacity%granule) && !(compiler_capacity%granule) &&
              !(GU_NATIVE_MAP_BATCH%granule),"mappable prefixes");
Backing& pages(const Block* head) { return head==first?vm_pages:cc_pages; }
size_t rounded(size_t n) { return (n+granule-1)&~(granule-1); }
bool ensure(Backing& p,uintptr_t end) {
    const size_t need=rounded(end-p.base);
    if(need>p.limit) return false;
    size_t at=p.bytes;
    while(at<need) {
        size_t n=need-at>GU_NATIVE_MAP_BATCH?GU_NATIVE_MAP_BATCH:need-at;
        if(!en_map(p.base+at,n)) {
            if(at>p.bytes && !en_unmap(reinterpret_cast<void*>(p.base+p.bytes),at-p.bytes))
                en_exit(1);
            return false;
        }
        at+=n;
        if(at>p.peak) p.peak=at;
    }
    p.bytes=at;
    return true;
}
void trim(Backing& p,size_t need) {
    if(need>=p.bytes) return;
    if(!en_unmap(reinterpret_cast<void*>(p.base+need),p.bytes-need)) en_exit(1);
    p.bytes=need;
}
void trim_compiler() {
    const Block* last=compiler_first;
    while(last->next) last=last->next;
    uintptr_t end=reinterpret_cast<uintptr_t>(last+1)+(last->free?0:last->size);
    trim(cc_pages,rounded(end-cc_pages.base));
}
#endif

void say(const char* s) {
    if(!en_write(s,std::strlen(s))) en_exit(1);
}
void release(Block* b) {
    b->free=true;
    if(b->next && b->next->free) {
        Block* next=b->next;
        b->size+=sizeof(Block)+next->size;
        b->next=next->next;
        if(b->next) b->next->prev=b;
    }
    if(b->prev && b->prev->free) {
        Block* prev=b->prev;
        prev->size+=sizeof(Block)+b->size;
        prev->next=b->next;
        if(prev->next) prev->next->prev=prev;
    }
}
#ifdef EID_NATIVE_MEMORY
struct ArenaPeak { size_t live, peak; };
static ArenaPeak vm_use{}, cc_use{};
constexpr size_t charge(const Block* b) { return sizeof(Block)+b->size; }
ArenaPeak& measured(const Block* head) { return head==first?vm_use:cc_use; }
#endif
void arena_release(Block* head,Block* b) {
#ifdef EID_NATIVE_MEMORY
    measured(head).live-=charge(b);
#else
    (void)head;
#endif
    release(b);
}
void* arena_alloc(Block* head,void* old,size_t oldsize,size_t want) {
    auto* b=old?static_cast<Block*>(old)-1:nullptr;
    if(!want) { if(b) arena_release(head,b); return nullptr; }
    if(want>SIZE_MAX-15) return nullptr;
    size_t need=(want+15)&~size_t(15);
    if(b && b->size>=need) return old;
    for(Block* f=head;f;f=f->next) if(f->free && f->size>=need) {
        const bool split=f->size-need>=sizeof(Block)+16;
#ifdef EID_NATIVE_DEMAND
        // Commit before touching either payload or split header. In-place
        // realloc already has its old full span backed.
        const size_t span=split?need+sizeof(Block):f->size;
        if(!ensure(pages(head),reinterpret_cast<uintptr_t>(f+1)+span)) return nullptr;
#endif
        if(split) {
            auto* right=reinterpret_cast<Block*>(reinterpret_cast<unsigned char*>(f+1)+need);
            ::new(static_cast<void*>(right)) Block{f,f->next,f->size-need-sizeof(Block),true};
            if(right->next) right->next->prev=right;
            f->size=need;
            f->next=right;
        }
        f->free=false;
#ifdef EID_NATIVE_MEMORY
        auto& use=measured(head);
        use.live+=charge(f);
        if(use.peak<use.live) use.peak=use.live;
#endif
        if(b) {
            const size_t n=oldsize<b->size?oldsize:b->size;
            std::memcpy(f+1,old,n);
            arena_release(head,b);
        }
        return f+1;
    }
    return nullptr;
}
#ifdef EID_NATIVE_MEMORY
// Use a fixed stack buffer and one write per record. Reporting must not
// allocate in either arena or alter the window's high-water mark.
constexpr const char* memory_labels[]={
    " mapped="," live="," peak="," headers="," free="," largest=",
#ifdef EID_NATIVE_DEMAND
    " backed="," backing_peak=",
#endif
};
constexpr size_t memory_fields=sizeof(memory_labels)/sizeof(memory_labels[0]);
constexpr size_t text_length(const char* text) {
    size_t n=0;
    while(text[n]) ++n;
    return n;
}
constexpr size_t labels_length() {
    size_t n=0;
    for(const char* label:memory_labels) n+=text_length(label);
    return n;
}
constexpr const char memory_prefix[]="EIDOLON_MEM ";
constexpr size_t memory_arena_max=sizeof("compiler")-1;
// Enough decimal digits for any size_t (3 per byte covers log10(256)).
constexpr size_t memory_digits=3*sizeof(size_t);
// Every value at full width, every label, the longest arena and a newline.
constexpr size_t memory_line_max=sizeof(memory_prefix)-1+memory_arena_max+
    labels_length()+memory_fields*memory_digits+1;
template<size_t N>
void memory_line(const char (&arena)[N],const Block* head,const ArenaPeak& use,size_t mapped) {
    static_assert(N-1<=memory_arena_max,"arena name fits the memory line");
    size_t free_bytes=0,largest=0,headers=0,recount=0;
    for(auto* b=head;b;b=b->next) {
        headers+=sizeof(Block);
        if(b->free) {
            free_bytes+=b->size;
            if(largest<b->size) largest=b->size;
        } else recount+=charge(b);
    }
    if(recount!=use.live || use.peak<use.live) en_exit(1);
    const size_t values[]={
        mapped,use.live,use.peak,headers,free_bytes,largest,
#ifdef EID_NATIVE_DEMAND
        pages(head).bytes,pages(head).peak,
#endif
    };
    static_assert(sizeof(values)/sizeof(values[0])==memory_fields,
                  "one value per memory label");
    char line[memory_line_max];
    size_t n=0;
    auto append=[&](const char* text) { while(*text) line[n++]=*text++; };
    append(memory_prefix); append(arena);
    for(size_t i=0;i<memory_fields;i++) {
        append(memory_labels[i]);
        char digits[memory_digits];
        size_t k=0;
        size_t v=values[i];
        do { digits[k++]=char('0'+v%10); v/=10; } while(v);
        while(k) line[n++]=digits[--k];
    }
    line[n++]='\n';
    if(!en_write(line,n)) en_exit(1);
}
void memory_report() {
    memory_line("compiler",compiler_first,cc_use,compiler_capacity);
    memory_line("vm",first,vm_use,capacity);
}
#endif
#ifdef EID_NATIVE_SOURCE
// REPL state resets after each line and :reset replaces the Lua VM, but
// neither action replaces the worker that owns a resident sealed draft.
static bool allocation_failed;
void* observe_allocation(void* result,size_t want) {
    if(want && !result) allocation_failed=true;
    return result;
}
#endif
void* allocate(void*,void* old,size_t oldsize,size_t want) {
    void* result=want>capacity?nullptr:arena_alloc(first,old,oldsize,want);
#ifdef EID_NATIVE_SOURCE
    return observe_allocation(result,want);
#else
    return result;
#endif
}
#ifndef EID_NATIVE_SOURCE
bool native_request(unsigned op,const char* path,const char* payload) {
    ei_request q{};
    ei_reply r{};
    q.op=op;
    const size_t name=std::strlen(path);
    if(name>=EI_PATH) return false;
    std::memcpy(q.path,path,name);
    if(payload) {
        size_t n=std::strlen(payload);
        if(n>EI_DATA) return false;
        q.n=unsigned(n);
        std::memcpy(q.bytes,payload,n);
    } else if(op==EI_READ) q.n=EI_DATA;
    if(!en_storage(&q,&r) || r.rc) return false;
    return op!=EI_READ || (en_write(r.bytes,r.n) && en_write("\n",1));
}
#endif
void bind(lua_State* L,const char* name,lua_CFunction f) {
    lua_pushcfunction(L,f,name);
    lua_pushstring(L,name);
    lua_call(L,1,0);
}
struct Input {
    unsigned polls=0;
#ifdef EID_NATIVE_SOURCE
    size_t output=0;
    unsigned module_depth=0;
    bool timed_out=false, output_failed=false, disconnected=false, stored_script=false;
#endif
};
Input& input(lua_State* L) { return *static_cast<Input*>(lua_callbacks(L)->userdata); }
void interrupt(lua_State* L,int gc) {
    if(gc>=0) return;
    auto& state=input(L);
#ifdef EID_NATIVE_SOURCE
    if(state.stored_script) return;
#endif
    if((++state.polls&4095u)==0 && en_call(GU_BUDGET,0,0,0)<=GU_SOFT_TICKS) {
#ifdef EID_NATIVE_SOURCE
        state.timed_out=true;
#endif
        luaL_error(L,"native Luau deadline");
    }
}
void init_vm() {
    first=reinterpret_cast<Block*>(GU_ANON_LOW);
    ::new(static_cast<void*>(first)) Block{nullptr,nullptr,capacity-sizeof(Block),true};
}
void bind_base(lua_State* L,Input& state) {
    lua_callbacks(L)->userdata=&state;
    lua_callbacks(L)->interrupt=interrupt;
    bind(L,"",luaopen_base);
    bind(L,"math",luaopen_math);
    bind(L,"string",luaopen_string);
    bind(L,"table",luaopen_table);
}
#ifndef EID_NATIVE_SOURCE
int run(const char* start,size_t size,double* out) {
    init_vm();
    lua_State* L=lua_newstate(allocate,nullptr);
    if(!L) return 1;
    Input state;
    bind_base(L,state);
    luaL_sandbox(L);
    int rc=luau_load(L,"=native",start,size,0);
    if(!rc) rc=lua_pcall(L,0,1,0);
    if(rc) {
        const char* error=lua_tostring(L,-1);
        say("Luau error: "); say(error?error:"non-string error"); say("\n");
    } else if(out) {
        if(lua_type(L,-1)!=LUA_TNUMBER) rc=1;
        else *out=lua_tonumber(L,-1);
    } else if(!lua_isnil(L,-1)) {
        size_t n=0;
        const char* result=lua_tolstring(L,-1,&n);
        if(result) {
            if(n>4096 || !en_write(result,n)) rc=1;
            else say("\n");
        }
    }
    lua_close(L);
    return rc;
}
int run_fixture(const char* start,const char* end,double* out) {
    return run(start,size_t(reinterpret_cast<uintptr_t>(end)-reinterpret_cast<uintptr_t>(start)),out);
}
#else
size_t patharg(lua_State* L,int index,char* dest,size_t capacity) {
    size_t n=0;
    const char* path=luaL_checklstring(L,index,&n);
    if(!n || n>=capacity || std::memchr(path,0,n)) luaL_error(L,"fs: invalid path");
    std::memcpy(dest,path,n);
    return n;
}
void pathname(lua_State* L,ei_request& q) { (void)patharg(L,1,q.path,sizeof(q.path)); }
uint64_t number(lua_State* L,int index,uint64_t fallback,uint64_t max) {
    if(lua_isnoneornil(L,index)) return fallback;
    double n=luaL_checknumber(L,index);
    if(!(n>=0 && n<=double(max)) || double(uint64_t(n))!=n)
        luaL_error(L,"fs: expected bounded nonnegative integer");
    return uint64_t(n);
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
// The files in the sealed draft that :edit made. Any begin or discard in
// this worker forgets them, so a draft from elsewhere is never taken for
// the editor's. Outside the VM: :reset keeps the draft too.
constexpr unsigned editor_files=8;
// What storage stages for one draft (EFS_RAM_PAGES). Checked here as well so
// that a save too large for it is refused before the earlier draft is dropped.
constexpr unsigned editor_draft_bytes=256*1024;
struct EditorDraft { char paths[editor_files][EI_PATH]; unsigned count; };
static EditorDraft editor_draft;
const char* fs_reason(int rc) {
    switch(rc) {
    case ES_IO: return "storage error";
    case ES_FORMAT: return "damaged storage";
    case ES_PATH: return "invalid path";
    case ES_MISSING: return "not found";
    case ES_EXISTS: return "already exists";
    case ES_KIND: return "wrong kind of object";
    case ES_LIMIT: return "limit reached";
    case ES_STATE: return "not possible in the current draft state";
    case ES_DENIED: return "not permitted";
    case ES_STALE: return "stale reference";
    default: return "refused by storage";
    }
}
int fs_op(lua_State* L,unsigned op,bool missing_ok=false) {
    ei_request q{};
    ei_reply r{};
    q.op=op;
    const bool dir=op>=EI_DIR_READ && op<=EI_DIR_SEAL;
    if((op>=EI_CAP_READ && op<=EI_CAP_SEAL) || dir) {
        size_t n=0;
        const char* handle=luaL_checklstring(L,1,&n);
        if(n!=sizeof(q.capability)) luaL_error(L,"fs: invalid file capability");
        std::memcpy(&q.capability,handle,n);
    }
    if(op==EI_WRITE || op==EI_WRITE_AT || op==EI_READ || op==EI_STAT || op==EI_MKDIR)
        pathname(L,q);
    if(op==EI_READ || op==EI_CAP_READ || op==EI_WRITE_AT || op==EI_CAP_WRITE_AT)
        q.offset=number(L,2,0,uint64_t(UINT32_MAX)*4096);
    if(op==EI_READ || op==EI_CAP_READ) q.n=unsigned(number(L,3,EI_DATA,EI_DATA));
    if(op==EI_WRITE || op==EI_WRITE_AT || op==EI_CAP_WRITE || op==EI_CAP_WRITE_AT) {
        size_t n=0;
        const char* data=luaL_checklstring(L,(op==EI_WRITE || op==EI_CAP_WRITE)?2:3,&n);
        if(n>EI_DATA) luaL_error(L,"fs: write limit");
        q.n=unsigned(n);
        std::memcpy(q.bytes,data,n);
    }
    if(dir && op!=EI_DIR_SEAL) {
        (void)patharg(L,2,q.path,sizeof(q.path));
        if(op==EI_DIR_READ) {
            q.offset=number(L,3,0,uint64_t(UINT32_MAX)*4096);
            q.n=unsigned(number(L,4,EI_DATA,EI_DATA));
        } else if(op==EI_DIR_RENAME) {
            q.n=unsigned(patharg(L,3,reinterpret_cast<char*>(q.bytes),EI_PATH));
        } else {
            size_t n=0;
            const char* data=luaL_checklstring(L,3,&n);
            if(n>EI_DATA) luaL_error(L,"fs: write limit");
            q.n=unsigned(n);
            std::memcpy(q.bytes,data,n);
        }
    }
    if(!en_storage(&q,&r)) {
        input(L).disconnected=true;
        luaL_error(L,"fs: controller connection lost");
    }
    if(missing_ok && r.rc==ES_MISSING) { lua_pushnil(L); return 1; }
    if(r.rc) luaL_error(L,"fs: %s (%d)",fs_reason(r.rc),r.rc);
    if(op==EI_BEGIN || op==EI_DISCARD) editor_draft.count=0;
    if(op==EI_CAP_GRANTED) {
        lua_pushlstring(L,reinterpret_cast<const char*>(&r.value),sizeof(r.value));
        return 1;
    }
    if(op==EI_READ || op==EI_CAP_READ || op==EI_DIR_READ) {
        lua_pushlstring(L,reinterpret_cast<const char*>(r.bytes),r.n);
        return 1;
    }
    if(op==EI_STAT || op==EI_CAP_STAT) {
        lua_createtable(L,0,4);
        lua_pushstring(L,r.kind==2?"directory":"file"); lua_setfield(L,-2,"kind");
        lua_pushnumber(L,double(r.value)); lua_setfield(L,-2,"size");
        stat_times(L,r);
        return 1;
    }
    if(op==EI_GENERATION) {
        char value[24];
        int n=std::snprintf(value,sizeof(value),"%llu",static_cast<unsigned long long>(r.value));
        if(n<=0 || size_t(n)>=sizeof(value)) luaL_error(L,"fs: generation formatting failed");
        lua_pushlstring(L,value,size_t(n));
        return 1;
    }
    return 0;
}
template<unsigned op> int fs_call(lua_State* L) { return fs_op(L,op); }

template<unsigned op> int journal_call(lua_State* L) {
    ei_request q{};
    ei_reply r{};
    q.op=op;
    if(op==EI_JOURNAL_OPEN) pathname(L,q);
    if(op==EI_JOURNAL_RESUME) {
        size_t n=0;
        const char* token=luaL_checklstring(L,1,&n);
        if(n>EI_JOURNAL_DATA) { lua_pushliteral(L,"refused"); return 1; }
        q.n=unsigned(n);
        std::memcpy(q.bytes,token,n);
    }
    if(op==EI_JOURNAL_READ) {
        q.offset=(number(L,2,0,uint64_t(UINT32_MAX)*4096)<<16)|number(L,1,0,UINT16_MAX);
    }
    if(op==EI_JOURNAL_QUERY || op==EI_JOURNAL_CLOSE) q.offset=number(L,1,0,UINT16_MAX);
    if(op==EI_JOURNAL_APPEND) {
        const unsigned handle=unsigned(number(L,1,0,UINT16_MAX));
        q.path[0]=char(handle&255); q.path[1]=char(handle>>8);
        q.offset=number(L,2,0,UINT16_MAX);
        size_t n=0;
        const char* data=luaL_checklstring(L,3,&n);
        if(!n || n>EI_JOURNAL_DATA) luaL_error(L,"journal: expected 1 to 160 bytes");
        q.n=unsigned(n);
        std::memcpy(q.bytes,data,n);
    }
    if(!en_storage(&q,&r)) {
        input(L).disconnected=true;
        luaL_error(L,"journal: controller connection lost");
    }
    static const char* const status[]={"ok","absent","stale","conflict","retry","refused","storage","limit","resync"};
    if(op==EI_JOURNAL_SCOPE) {
        if(r.rc==EJ_OK && r.n && r.n<=EI_JOURNAL_DATA)
            lua_pushlstring(L,reinterpret_cast<const char*>(r.bytes),r.n);
        else lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L,r.rc>=0 && unsigned(r.rc)<sizeof(status)/sizeof(*status)?status[r.rc]:"storage");
    if(op==EI_JOURNAL_RESUME) return 1;
    if(op==EI_JOURNAL_FRESH) {
        if(r.rc==EJ_OK && r.n && r.n<=EI_JOURNAL_DATA)
            lua_pushlstring(L,reinterpret_cast<const char*>(r.bytes),r.n);
        else lua_pushnil(L);
        return 2;
    }
    if(r.rc!=EJ_OK) { lua_pushnil(L); return 2; }
    if(op==EI_JOURNAL_READ) lua_pushlstring(L,reinterpret_cast<const char*>(r.bytes),r.n);
    else lua_pushnumber(L,double(r.value));
    return 2;
}

void emit(lua_State* L,const char* text,size_t n) {
    auto& state=input(L);
    constexpr size_t limit=65536;
    if(n>limit-state.output || !en_write(text,n)) {
        state.output_failed=true;
        luaL_error(L,"output budget exceeded or unavailable");
    }
    state.output+=n;
}
int render(lua_State* L,int first,int last) {
    for(int i=first;i<=last;++i) {
        size_t n=0;
        const char* value=luaL_tolstring(L,i,&n);
        if(i!=first) emit(L,"\t",1);
        emit(L,value,n);
        lua_pop(L,1);
    }
    emit(L,"\n",1);
    return 0;
}
int print(lua_State* L) { return render(L,1,lua_gettop(L)); }

bool package_exchange(lua_State* L,const ei_request& q,ei_reply& r) {
    if(en_storage(&q,&r)) return true;
    input(L).disconnected=true;
    return false;
}
unsigned& package_depth(lua_State* L) { return input(L).module_depth; }
#include "../shell/eid_luau_packages.inl"

// keyboard: key events for programs. capture(true) takes keys from the line
// editor until capture(false) or the end of the session.
int key_capture(lua_State* L) {
    lua_pushboolean(L,en_key_capture(lua_toboolean(L,1)));
    return 1;
}
int key_next(lua_State* L) {
    const double wait=luaL_optnumber(L,1,0);
    if(!(wait>=0 && wait<=GU_KEY_WAIT_MAX)) luaL_argerror(L,1,"milliseconds 0 to 60000");
    gu_key k{};
    if(!en_key_next(static_cast<unsigned>(wait),&k)) { lua_pushnil(L); return 1; }
    k.name[sizeof(k.name)-1]=0;
    lua_createtable(L,0,8);
    lua_pushstring(L,k.name); lua_setfield(L,-2,"key");
    lua_pushinteger(L,k.key); lua_setfield(L,-2,"code");
    lua_pushboolean(L,k.down); lua_setfield(L,-2,"down");
    if(k.text_len && k.text_len<=sizeof(k.text)) {
        lua_pushlstring(L,reinterpret_cast<const char*>(k.text),k.text_len);
        lua_setfield(L,-2,"text");
    }
    lua_pushboolean(L,k.mods&1); lua_setfield(L,-2,"shift");
    lua_pushboolean(L,k.mods&2); lua_setfield(L,-2,"ctrl");
    lua_pushboolean(L,k.mods&4); lua_setfield(L,-2,"alt");
    lua_pushboolean(L,k.mods&8); lua_setfield(L,-2,"altgr");
    return 1;
}
int key_layout(lua_State* L) {
    lua_pushstring(L,en_key_layout()?"uk":"us");
    return 1;
}

static int model_refused(lua_State* L) {
    lua_pushnil(L);
    lua_pushliteral(L,"model request refused");
    return 2;
}

static int model_complete(lua_State* L) {
    luaL_checktype(L,1,LUA_TTABLE);
    const int count=lua_objlen(L,1);
    if(count<1 || count>8) return model_refused(L);
    char packet[GU_MODEL_PROMPT_MAX];
    packet[0]=static_cast<char>(count);
    size_t at=1;
    for(int i=1;i<=count;i++) {
        lua_rawgeti(L,1,i);
        if(lua_type(L,-1)!=LUA_TTABLE) return model_refused(L);
        lua_pushliteral(L,"role");
        lua_rawget(L,-2);
        size_t role_size=0;
        const char* role=lua_type(L,-1)==LUA_TSTRING?lua_tolstring(L,-1,&role_size):nullptr;
        const unsigned tag=!role?0:
            role_size==6 && !std::memcmp(role,"system",6)?1:
            role_size==4 && !std::memcmp(role,"user",4)?2:
            role_size==9 && !std::memcmp(role,"assistant",9)?3:0;
        lua_pop(L,1);
        lua_pushliteral(L,"content");
        lua_rawget(L,-2);
        size_t size=0;
        const char* content=lua_type(L,-1)==LUA_TSTRING?lua_tolstring(L,-1,&size):nullptr;
        if(!tag || !content || sizeof(packet)-at<3 || size>sizeof(packet)-at-3) return model_refused(L);
        packet[at++]=static_cast<char>(tag);
        packet[at++]=static_cast<char>(size);
        packet[at++]=static_cast<char>(size>>8);
        std::memcpy(packet+at,content,size);
        at+=size;
        lua_pop(L,2);
    }
    const uint64_t result=en_model_submit(packet,at);
    if(!result || result>GU_MODEL_REPLY_MAX+1) return model_refused(L);
    const size_t length=static_cast<size_t>(result-1);
    if(!length) { lua_pushliteral(L,""); return 1; }
    char* out=static_cast<char*>(lua_newuserdata(L,length));
    for(size_t offset=0;offset<length;) {
        const size_t chunk=length-offset>EI_DATA?size_t(EI_DATA):length-offset;
        if(!en_model_read(offset,out+offset,chunk)) {
            (void)en_model_read(0,nullptr,0);
            return model_refused(L);
        }
        offset+=chunk;
    }
    lua_pushlstring(L,out,length);
    return 1;
}

int conversation_refused(lua_State* L) {
    lua_pushnil(L);
    lua_pushliteral(L,"conversation request refused");
    return 2;
}

unsigned conversation_number(lua_State* L,int at,bool zero,unsigned max) {
    const double n=luaL_checknumber(L,at);
    if(!(n>=(zero?0:1) && n<=max) || n!=static_cast<unsigned>(n))
        luaL_argerror(L,at,"expected a bounded integer");
    return static_cast<unsigned>(n);
}

template<uint64_t op,unsigned maximum>
int conversation_write(lua_State* L) {
    constexpr bool open=op==GU_CONVERSATION_OPEN;
    unsigned id=open?0:conversation_number(L,1,false,UINT32_MAX);
    size_t n=0;
    const char* src=luaL_checklstring(L,open?1:2,&n);
    if(!n || n>maximum) return conversation_refused(L);
    auto* box=reinterpret_cast<volatile gu_mail*>(GU_MAIL);
    for(size_t i=0;i<n;++i) box->q.bytes[i]=static_cast<unsigned char>(src[i]);
    box->q.n=static_cast<unsigned>(n);
    const uint64_t result=en_call(op,id,0,0);
    if(!result || result>UINT32_MAX) return conversation_refused(L);
    if constexpr(!open) lua_gc(L,LUA_GCCOLLECT,0);
    lua_pushnumber(L,static_cast<double>(result));
    return 1;
}

int conversation_read(lua_State* L) {
    unsigned id=conversation_number(L,1,false,UINT32_MAX);
    unsigned after=conversation_number(L,2,true,UINT32_MAX);
    unsigned wait=lua_isnoneornil(L,3)?0:conversation_number(L,3,true,GU_CONVERSATION_POLL_MS);
    const uint64_t result=en_call(GU_CONVERSATION_READ,id,after,wait);
    if(!result) { lua_pushnil(L); return 1; }
    if(result<=after || result>UINT32_MAX) return conversation_refused(L);
    const auto* box=reinterpret_cast<const volatile gu_mail*>(GU_MAIL);
    gu_conversation_entry entry;
    auto* header=reinterpret_cast<unsigned char*>(&entry);
    for(size_t i=0;i<sizeof(entry);++i) header[i]=box->q.bytes[i];
    if(entry.sequence!=result || !entry.length || entry.length>GU_CONVERSATION_TEXT_MAX ||
       box->q.n!=sizeof(entry)+entry.length ||
       (entry.author!=GU_CONVERSATION_AGENT && entry.author!=GU_CONVERSATION_OPERATOR &&
        entry.author!=GU_CONVERSATION_PUBLICATION))
        return conversation_refused(L);
    char content[GU_CONVERSATION_TEXT_MAX];
    for(size_t i=0;i<entry.length;++i) content[i]=static_cast<char>(box->q.bytes[sizeof(entry)+i]);
    lua_createtable(L,0,3);
    lua_pushnumber(L,static_cast<double>(result)); lua_setfield(L,-2,"sequence");
    lua_pushstring(L,entry.author==GU_CONVERSATION_OPERATOR?"operator":
                     entry.author==GU_CONVERSATION_PUBLICATION?"publication":"agent"); lua_setfield(L,-2,"author");
    lua_pushlstring(L,content,entry.length); lua_setfield(L,-2,"text");
    return 1;
}

lua_State* open_shell(lua_State*& owner,Input& state,bool health=false,const gu_startup* startup=nullptr) {
    init_vm();
    owner=lua_newstate(allocate,nullptr);
    if(!owner) en_exit(1);
    bind_base(owner,state);
    const char* disabled[]={"getfenv","setfenv","loadstring","collectgarbage","newproxy","gcinfo","_G"};
    for(const char* name:disabled) { lua_pushnil(owner); lua_setglobal(owner,name); }
    lua_pushcfunction(owner,print,"print");
    lua_setglobal(owner,"print");
    if(!startup) install_package_loader(owner);
    static const luaL_Reg ops[]={
        {"begin",fs_call<EI_BEGIN>},{"write",fs_call<EI_WRITE>},{"seal",fs_call<EI_SEAL>},
        {"discard",fs_call<EI_DISCARD>},{"generation",fs_call<EI_GENERATION>},{"read",fs_call<EI_READ>},
        {"write_at",fs_call<EI_WRITE_AT>},{"stat",fs_call<EI_STAT>},{"mkdir",fs_call<EI_MKDIR>},
        {"granted",fs_call<EI_CAP_GRANTED>},{"read_cap",fs_call<EI_CAP_READ>},
        {"stat_cap",fs_call<EI_CAP_STAT>},{"close_cap",fs_call<EI_CAP_CLOSE>},
        {"write_cap",fs_call<EI_CAP_WRITE>},{"write_at_cap",fs_call<EI_CAP_WRITE_AT>},
        {"seal_cap",fs_call<EI_CAP_SEAL>},{"dir_read",fs_call<EI_DIR_READ>},
        {"dir_create",fs_call<EI_DIR_CREATE>},{"dir_replace",fs_call<EI_DIR_REPLACE>},
        {"dir_rename",fs_call<EI_DIR_RENAME>},{"dir_seal",fs_call<EI_DIR_SEAL>},{nullptr,nullptr}
    };
    if(!health && !startup) {
        luaL_register(owner,"fs",ops); lua_pop(owner,1);
        // Package health checks get no clock: an install must not depend on when it ran.
        bind(owner,"os",luaopen_os);
        static const luaL_Reg keyboard[]={
            {"capture",key_capture},{"next",key_next},{"layout",key_layout},{nullptr,nullptr}
        };
        luaL_register(owner,"keyboard",keyboard); lua_pop(owner,1);
        ei_request q{};
        ei_reply r{};
        q.op=EI_JOURNAL_AVAILABLE;
        if(en_storage(&q,&r) && !r.rc && r.value==1) {
            static const luaL_Reg journal[]={
                {"open",journal_call<EI_JOURNAL_OPEN>},{"read",journal_call<EI_JOURNAL_READ>},
                {"append",journal_call<EI_JOURNAL_APPEND>},{"query",journal_call<EI_JOURNAL_QUERY>},
                {"close",journal_call<EI_JOURNAL_CLOSE>},{"fresh",journal_call<EI_JOURNAL_FRESH>},
                {"resume",journal_call<EI_JOURNAL_RESUME>},{"scope",journal_call<EI_JOURNAL_SCOPE>},{nullptr,nullptr}
            };
            luaL_register(owner,"journal",journal); lua_pop(owner,1);
        }
    }
    if(!health && en_call(GU_MODEL_AVAILABLE,0,0,0)) {
        static const luaL_Reg model[]={{"complete",model_complete},{nullptr,nullptr}};
        luaL_register(owner,"model",model); lua_pop(owner,1);
    }
    uint64_t unused;
    if(startup && en_cap(startup,GU_CAP_CONVERSATION,&unused)) {
        static const luaL_Reg conversation[]={
            {"open",conversation_write<GU_CONVERSATION_OPEN,GU_CONVERSATION_NAME_MAX>},
            {"append",conversation_write<GU_CONVERSATION_APPEND,GU_CONVERSATION_TEXT_MAX>},
            {"read",conversation_read},{nullptr,nullptr}
        };
        luaL_register(owner,"conversation",conversation); lua_pop(owner,1);
    }
    luaL_sandbox(owner);
    lua_State* L=lua_newthread(owner);
    luaL_sandboxthread(L);
    // Mutable globals span independently compiled chunks. Never cache imports
    // against the original global bindings as if this environment were immutable.
    lua_setsafeenv(L,LUA_GLOBALSINDEX,false);
    return L;
}

struct Program { const char* data; size_t size; };
int execute(lua_State* L) {
    auto* p=static_cast<const Program*>(lua_touserdata(L,1));
    lua_settop(L,0);
    if(luau_load(L,"=native",p->data,p->size,0)) lua_error(L);
    lua_call(L,0,LUA_MULTRET);
    return lua_gettop(L)?render(L,1,lua_gettop(L)):0;
}

enum class Eval { ok, failed, more };
bool wants_more(const char* message,size_t n) {
    constexpr char marker[]="got <eof>";
    constexpr size_t len=sizeof(marker)-1;
    return n>=len && !std::memcmp(message+n-len,marker,len);
}
Eval eval(lua_State* L,const char* source,size_t n,bool expression=false,bool allow_more=false) {
    size_t size=0;
    char* program=nullptr;
    bool expr_more=false;
    try {
        if(expression && n<=EI_SOURCE) {
            static char prefixed[EI_SOURCE+7];
            std::memcpy(prefixed,"return ",7);
            std::memcpy(prefixed+7,source,n);
            program=luau_compile(prefixed,n+7,nullptr,&size);
            if(program && (!size || !program[0])) {
                expr_more=allow_more && size && wants_more(program+1,size-1);
                std::free(program); program=nullptr;
            }
        }
        if(!program) program=luau_compile(source,n,nullptr,&size);
    } catch(const std::exception& error) {
        say("Compiler failure: "); say(error.what()); say("\n");
        return Eval::failed;
    } catch(...) {
        say("Compiler failure\n");
        return Eval::failed;
    }
    if(!program || !size) {
        std::free(program);
        say("Compiler produced no bytecode\n");
        return Eval::failed;
    }
    if(!program[0]) {
        bool more=allow_more && (expr_more || wants_more(program+1,size-1));
        if(!more) {
            say("Compile error: ");
            if(size>4097 || !en_write(program+1,size-1)) say("diagnostic too long");
            say("\n");
        }
        std::free(program);
        return more?Eval::more:Eval::failed;
    }
    Program p{program,size};
    int rc=lua_cpcall(L,execute,&p);
    std::free(program);
    auto& state=input(L);
    if(rc) {
        say("Luau error: ");
        size_t n=0;
        const char* reason=lua_type(L,-1)==LUA_TSTRING?lua_tolstring(L,-1,&n):nullptr;
        if(!reason) say("non-string error");
        else if(n>4096 || !en_write(reason,n)) say("diagnostic too long");
        say("\n");
    } else if(state.timed_out || state.output_failed) {
        say(state.timed_out?"Luau error: native Luau deadline\n":"Luau error: output budget exceeded\n");
    }
    lua_settop(L,0);
    return rc || state.timed_out || state.output_failed || state.disconnected?Eval::failed:Eval::ok;
}
struct HealthRun { const gu_health* check; Program expression; };
int execute_health(lua_State* L) {
    auto& job=*static_cast<const HealthRun*>(lua_touserdata(L,1));
    lua_settop(L,0);
    lua_getglobal(L,"require");
    lua_pushstring(L,job.check->package);
    lua_call(L,1,0);
    if(job.expression.data) {
        if(luau_load(L,"=health",job.expression.data,job.expression.size,0)) lua_error(L);
        lua_call(L,0,1);
        if(lua_type(L,-1)!=LUA_TBOOLEAN || !lua_toboolean(L,-1))
            luaL_error(L,"check did not return true");
    }
    return 0;
}
int health_check(lua_State* L,const gu_health& check) {
    HealthRun job{&check,{}};
    char* compiled=nullptr;
    if(check.expression[0]) {
        char source[GU_LINE_BYTES+10];
        int n=std::snprintf(source,sizeof(source),"return (%s\n)",check.expression);
        if(n<0 || size_t(n)>=sizeof(source)) return 1;
        compiled=compile_module(source,size_t(n),job.expression.size);
        if(!compiled || !job.expression.size) { std::free(compiled); return 1; }
        job.expression.data=compiled;
    }
    int rc=lua_cpcall(L,execute_health,&job);
    std::free(compiled);
    auto& state=input(L);
    if(state.timed_out) say("eid health: execution deadline exceeded\n");
    else if(state.output_failed) say("eid health: output budget exceeded\n");
    else if(allocation_failed) say("eid health: allocation failed\n");
    else if(rc) {
        say("eid health: ");
        size_t n=0;
        const char* msg=lua_type(L,-1)==LUA_TSTRING?lua_tolstring(L,-1,&n):nullptr;
        if(!msg || n>4096 || !en_write(msg,n)) say("module or check failed");
        say("\n");
    }
    return rc || state.timed_out || state.output_failed || state.disconnected || allocation_failed;
}

// The editor is a trusted shell module, not a new privilege or a kernel
// file editor. Only the existing scoped IPC calls are supplied to it.
int editor_stat(lua_State* L) { return fs_op(L,EI_STAT,true); }
int editor_line(lua_State* L) {
    auto& state=input(L);
    if(state.disconnected) en_exit(1);
    if(state.timed_out || state.output_failed) luaL_error(L,"editor input unavailable");
    char line[GU_LINE_BYTES];
    const int n=en_line(line,lua_toboolean(L,1)?GU_PROMPT_EDITOR_TEXT:GU_PROMPT_EDITOR);
    state=Input{}; // GU_LINE renews the embedded shell's per-input budgets.
    if(n<0) lua_pushnil(L);
    else lua_pushlstring(L,line,size_t(n));
    return 1;
}
int editor_staged(lua_State* L) {
    lua_createtable(L,int(editor_draft.count),0);
    for(unsigned i=0;i<editor_draft.count;++i) {
        lua_pushstring(L,editor_draft.paths[i]);
        lua_rawseti(L,-2,int(i+1));
    }
    return 1;
}
int editor_mark(lua_State* L) {
    if(editor_draft.count==editor_files) luaL_error(L,"editor: too many draft files");
    char* path=editor_draft.paths[editor_draft.count];
    path[patharg(L,1,path,EI_PATH)]=0;
    ++editor_draft.count;
    return 0;
}
struct EditorRun { const char* path; Program program; };
int execute_editor(lua_State* L) {
    const auto& job=*static_cast<const EditorRun*>(lua_touserdata(L,1));
    lua_settop(L,0);
    if(luau_load(L,"=editor",job.program.data,job.program.size,0)) lua_error(L);
    lua_call(L,0,1); // module
    lua_getfield(L,1,"run");
    static const luaL_Reg io[]={{"read",editor_line},{"print",print},{nullptr,nullptr}};
    lua_newtable(L); luaL_register(L,nullptr,io);
    lua_getfield(L,1,"file");
    static const luaL_Reg storage[]={
        {"stat",editor_stat},{"read",fs_call<EI_READ>},{"generation",fs_call<EI_GENERATION>},
        {"begin",fs_call<EI_BEGIN>},{"write",fs_call<EI_WRITE>},
        {"write_at",fs_call<EI_WRITE_AT>},{"seal",fs_call<EI_SEAL>},
        {"discard",fs_call<EI_DISCARD>},{"staged",editor_staged},
        {"mark",editor_mark},{nullptr,nullptr}
    };
    lua_newtable(L); luaL_register(L,nullptr,storage);
    lua_pushstring(L,job.path);
    lua_pushinteger(L,EI_SOURCE); lua_pushinteger(L,EI_DATA);
    lua_pushinteger(L,int(editor_files)); lua_pushinteger(L,int(editor_draft_bytes));
    lua_call(L,6,1); // file adapter
    lua_pushinteger(L,EI_SOURCE);
    lua_call(L,3,0); // run(io, file, limit)
    return 0;
}
void edit(lua_State* owner,const char* path) {
    if(!*path || std::strlen(path)>=EI_PATH) { say("editor: invalid path\n"); return; }
    EditorRun job{path,{}};
    char* compiled=compile_module(reinterpret_cast<const char*>(editor_source),sizeof(editor_source),job.program.size);
    job.program.data=compiled;
    if(!compiled || !job.program.size) { std::free(compiled); say("editor: compiler failed\n"); return; }
    // Run against the sandboxed base environment, not the REPL's mutable
    // globals. The REPL thread stays alive on the owner's stack.
    const int top=lua_gettop(owner);
    const int rc=lua_cpcall(owner,execute_editor,&job);
    std::free(compiled);
    if(rc) {
        const char* reason=lua_tostring(owner,-1);
        say("editor: "); say(reason?reason:"failed"); say("\n");
    }
    lua_settop(owner,top);
}

/* Assemble one independent draft. No command is compiled while receiving it.
   Boot/controller publication is still explicit. Never abort a pre-existing draft. */
const char* paste_path(const char* line) {
    if(std::strncmp(line,":paste",6) || (line[6] && line[6]!=' ' && line[6]!='\t')) return nullptr;
    const char* path=line+6;
    while(*path==' ' || *path=='\t') ++path;
    return path;
}

bool paste(const char* path,char (&source)[EI_SOURCE],Input& state) {
    const size_t plen=path?std::strlen(path):0;
    size_t used=0;
    bool invalid=!plen || plen>=EI_PATH;
    if(!path) say("paste: unfinished expression; discarding through :end or :cancel\n");
    else if(invalid) say("paste: invalid path; discarding through :end or :cancel\n");
    else say("Paste ASCII Luau, then :end; :cancel discards input.\n");
    const volatile gu_mail* box=reinterpret_cast<const volatile gu_mail*>(GU_MAIL);
    for(;;) {
        char line[EI_DATA];
        const uint64_t n=en_call(GU_PASTE_LINE,0,0,0);
        if(n>=sizeof(line)) {
            if(n==sizeof(line) && !invalid) say("paste: overlong line; waiting for :end or :cancel\n");
            invalid=true;
            continue;
        }
        for(size_t i=0;i<n;i++) line[i]=char(box->q.bytes[i]);
        line[n]=0;
        if(!std::strcmp(line,":cancel")) { say("paste cancelled\n"); return true; }
        if(!std::strcmp(line,":end")) break;
        if(invalid) continue;
        const size_t skip=n>=2 && line[0]==':' && line[1]==':'?1:0;
        if(n-skip+1>sizeof(source)-used) {
            say("paste: exceeds 64 KiB; waiting for :end or :cancel\n");
            invalid=true;
            continue;
        }
        std::memcpy(source+used,line+skip,n-skip);
        used+=n-skip;
        source[used++]='\n';
    }
    if(invalid) { say("paste rejected; no draft created\n"); return false; }

    ei_request q{};
    ei_reply r{};
    auto send=[&]() {
        if(!en_storage(&q,&r)) state.disconnected=true;
        return !state.disconnected && !r.rc;
    };
    q.op=EI_BEGIN;
    if(!send()) { say("paste: cannot begin draft\n"); return false; }
    editor_draft.count=0;
    std::memcpy(q.path,path,plen);
    bool ok=true;
    for(size_t at=0;;at+=q.n) {
        q.op=at?EI_WRITE_AT:EI_WRITE;
        q.offset=at;
        q.n=unsigned(used-at>EI_DATA?size_t(EI_DATA):used-at);
        std::memcpy(q.bytes,source+at,q.n);
        if(!(ok=send()) || at+q.n==used) break;
    }
    if(ok) {
        q.op=EI_SEAL; q.n=0;
        if(send()) { say("paste sealed; :run it now, :commit to publish\n"); return true; }
    }
    if(!state.disconnected) {
        q.op=EI_DISCARD; q.n=0;
        if(!send()) state.disconnected=true;
    }
    say("paste: could not seal draft\n");
    return false;
}

/* Read your own writes: with a draft open, its view (including a sealed
   paste) is what runs; otherwise the published file. Running a draft gives
   it no authority the shell does not already have. */
bool stored(lua_State* L,const char* path) {
    const size_t plen=std::strlen(path);
    if(!plen || plen>=EI_PATH) return false;
    ei_request q{};
    ei_reply r{};
    q.op=EI_STAT;
    std::memcpy(q.path,path,plen);
    if(!en_storage(&q,&r) || r.rc || r.kind!=1 || r.value>EI_SOURCE) return false;
    static char source[EI_SOURCE];
    size_t total=size_t(r.value);
    q.op=EI_READ;
    for(size_t at=0;at<total;) {
        q.offset=at;
        q.n=unsigned(total-at>EI_DATA?size_t(EI_DATA):total-at);
        if(!en_storage(&q,&r) || r.rc || r.n!=q.n) return false;
        std::memcpy(source+at,r.bytes,r.n);
        at+=r.n;
    }
    return !std::memchr(source,0,total) && eval(L,source,total)==Eval::ok;
}

#ifdef EID_NATIVE_STORED_SCRIPT
int run_granted_script(const gu_startup& startup) {
    uint64_t handle=0;
    unsigned files=0;
    const auto* caps=reinterpret_cast<const gu_cap*>(startup.caps);
    for(uint64_t i=0;i<startup.ncaps;++i)
        if(caps[i].kind==GU_CAP_FILE_READ) { handle=caps[i].handle; ++files; }
    if(!handle || files!=1 || startup.argc!=1) {
        say("luau: exactly one file grant and no arguments required\n");
        return 1;
    }
    static char source[EI_SOURCE];
    size_t total=0;
    for(;;) {
        char probe;
        size_t got=0;
        const size_t remaining=sizeof(source)-total;
        if(!en_cap_read(handle,total,remaining?source+total:&probe,
                        remaining>EI_DATA?size_t(EI_DATA):remaining?remaining:1,&got) ||
           (!remaining && got)) {
            say("luau: cannot read script or script exceeds 64 KiB\n");
            return 1;
        }
        if(!got) break;
        total+=got;
    }
    if(!en_cap_close(handle) || std::memchr(source,0,total)) {
        say("luau: cannot use granted script\n");
        return 1;
    }
    constexpr size_t initial_vm_bytes=256*1024;
    if(!ensure(vm_pages,vm_pages.base+initial_vm_bytes)) return 1;
    std::memset(reinterpret_cast<void*>(vm_pages.base),0,initial_vm_bytes);
    Input state;
    state.stored_script=true;
    lua_State* owner=nullptr;
    lua_State* L=open_shell(owner,state,false,&startup);
    const bool ok=eval(L,source,total)==Eval::ok;
    lua_close(owner);
    return !ok || allocation_failed;
}
#endif
#endif
}

#ifdef EID_NATIVE_SOURCE
extern "C" void* malloc(size_t n) noexcept {
    return observe_allocation(arena_alloc(compiler_first,nullptr,0,n?n:1),n?n:1);
}
extern "C" void free(void* p) noexcept {
    if(p) arena_release(compiler_first,static_cast<Block*>(p)-1);
}
extern "C" void* realloc(void* p,size_t n) noexcept {
    size_t old=p?(static_cast<Block*>(p)-1)->size:0;
    return observe_allocation(arena_alloc(compiler_first,p,old,n),n);
}
extern "C" void* calloc(size_t a,size_t b) noexcept {
    if(b && a>SIZE_MAX/b) return nullptr;
    size_t n=a*b;
    void* p=malloc(n);
    if(p) std::memset(p,0,n);
    return p;
}
#endif

// os.clock(): seconds since boot on the kernel's calibrated monotonic
// clock, not processor time. A C++ symbol, like the lua_clock it replaces
// in loslib.cpp.
double eid_os_clock() {
    gu_time now;
    if(!en_clock(GU_CLOCK_MONOTONIC,&now)) return 0.0;
    return double(now.seconds)+double(now.nanoseconds)*1e-9;
}

double lua_clock() {
    // Internal GC/profiling timebase only. No wall clock or Lua os module.
    unsigned lo,hi;
    __asm__ volatile("lfence; rdtsc":"=a"(lo),"=d"(hi)::"memory");
    uint64_t now=(uint64_t(hi)<<32)|lo;
    if(!first_tsc) first_tsc=now;
    return double(now-first_tsc)*1e-9;
}

extern "C" [[noreturn]] void en_entry(uint64_t startup_record) {
#ifndef EID_NATIVE_STORED_SCRIPT
    (void)startup_record;
#endif
    uint16_t cs;
    __asm__ volatile("mov %%cs,%0":"=r"(cs));
    if((cs&3)!=3) en_exit(1);
#ifdef EID_NATIVE_DEMAND
    if(!ensure(vm_pages,vm_pages.base+sizeof(Block)) ||
       !ensure(cc_pages,cc_pages.base+sizeof(Block))) en_exit(1);
#else
    for(uint64_t off=0;off<capacity;off+=GU_NATIVE_MAP_BATCH)
        if(!en_map(GU_ANON_LOW+off,GU_NATIVE_MAP_BATCH)) en_exit(1);
#ifdef EID_NATIVE_SOURCE
    for(uint64_t off=0;off<compiler_capacity;off+=GU_NATIVE_MAP_BATCH)
        if(!en_map(GU_ANON_HIGH+off,GU_NATIVE_MAP_BATCH)) en_exit(1);
#endif
#endif
#ifdef EID_NATIVE_SOURCE
    compiler_first=reinterpret_cast<Block*>(GU_ANON_HIGH);
    ::new(static_cast<void*>(compiler_first)) Block{nullptr,nullptr,compiler_capacity-sizeof(Block),true};
#endif
    for(auto it=__native_init_start;it!=__native_init_end;++it) (*it)();
#ifdef EID_NATIVE_STORED_SCRIPT
    gu_startup startup{};
    en_exit(en_startup(startup_record,&startup)?run_granted_script(startup):1);
#endif
#ifdef EID_NATIVE_SOURCE
    Input state;
    lua_State* owner=nullptr;
    gu_health check{};
    if(en_health(&check)) {
        lua_State* L=open_shell(owner,state,true);
        en_exit(health_check(L,check));
    }
    say("EIDOLON_NATIVE_LUAU SOURCE CPL3 interpreter only\n");
    lua_State* L=open_shell(owner,state);
    bool failed=false, reported_allocation_failure=false;
    static char pending[EI_SOURCE];
    size_t length=0;
    for(;;) {
        char line[GU_LINE_BYTES];
        int n=en_line(line,length?GU_PROMPT_CONTINUE:GU_PROMPT_NATIVE_LUAU);
        state=Input{};
        if(n<-1) {
            // Never interpret the prefix of a rejected header as :paste.
            // Refuse an incomplete expression rather than compile it with
            // a line silently omitted.
            if(length) { say("unfinished expression discarded\n"); length=0; }
            continue;
        }
        // A recognized ASCII paste consumes its body even on overflow.
        // Passing null in a continuation leaves the pending source untouched.
        if(const char* path=paste_path(line)) {
            (void)paste(length?nullptr:n<0?"":path,pending,state);
            if(state.disconnected) en_exit(1);
            continue;
        }
        if(n<0 || std::memchr(line,0,size_t(n))) {
            say(n<0?"input too long\n":"expected NUL-free Luau source\n");
            length=0; failed=true; continue;
        }
#ifdef EID_NATIVE_MEMORY
        if(!length && !std::strcmp(line,":mem")) { memory_report(); continue; }
        if(!length) {
            cc_use.peak=cc_use.live;
            vm_use.peak=vm_use.live;
#ifdef EID_NATIVE_DEMAND
            cc_pages.peak=cc_pages.bytes;
            vm_pages.peak=vm_pages.bytes;
#endif
        }
#endif
        if(!std::strcmp(line,":quit")) en_exit(failed || allocation_failed || length?1:0);
        if(!length && !std::strcmp(line,":commit")) {
            /* The resident asks the person at the console; this shell waits. */
            if(allocation_failed) say("Luau allocation failed; this worker cannot publish a draft\n");
            else say(en_call(GU_PUBLISH,0,0,0)?"published\n":"not published\n");
            continue;
        }
        if(!std::strcmp(line,":cancel")) { length=0; continue; }
        if(!length && !std::strcmp(line,":reset")) {
            lua_close(owner);
#ifdef EID_NATIVE_DEMAND
            if(!first->free || first->next) en_exit(1);
            trim(vm_pages,granule);
#endif
            L=open_shell(owner,state);
        } else if(!length && !std::strcmp(line,":help")) {
            say(":edit PATH | :paste PATH | :run PATH | :commit | :eval SOURCE | :cancel | :reset | :quit\n"
                ":run reads this shell's draft first; :commit asks the console to publish it\n"
                "fs.begin, read, stat, mkdir, write, write_at, seal, discard, generation\n"
                "eid-cap: fs.granted, read_cap, stat_cap, close_cap\n"
                "eid-cap-rw also: fs.write_cap, write_at_cap, seal_cap\n"
                "eid-cap-dir: fs.granted, dir_read, dir_create, dir_replace, dir_rename, dir_seal, close_cap\n"
                "eid-working-copy: directory operations read private edits over the launch snapshot\n");
        } else if(!length && (!std::strcmp(line,":edit") || !std::strncmp(line,":edit ",6))) {
            edit(owner,line+5+(line[5]!=0));
        } else if(!length && !std::strncmp(line,":run ",5)) {
            if(!stored(L,line+5)) { say("stored source not run\n"); failed=true; }
        } else if(!length && !std::strncmp(line,":eval ",6)) {
            if(eval(L,line+6,size_t(n)-6)!=Eval::ok) failed=true;
        } else if(n || length) {
            if(size_t(n)>sizeof(pending)-length) {
                say("pending source exceeds 64 KiB\n"); length=0; failed=true; continue;
            }
            std::memcpy(pending+length,line,size_t(n));
            length+=size_t(n);
            Eval result=eval(L,pending,length,true,true);
            if(result==Eval::more && length<sizeof(pending)) pending[length++]='\n';
            else {
                if(result==Eval::more) say("pending source exceeds 64 KiB\n");
                length=0;
                if(result!=Eval::ok) failed=true;
            }
        }
#ifdef EID_NATIVE_DEMAND
        trim_compiler();
#endif
        if(allocation_failed && !reported_allocation_failure) {
            say("Luau allocation failed; this worker cannot publish a draft\n");
            reported_allocation_failure=true;
        }
        if(state.disconnected) en_exit(1);
    }
#else
    say("EIDOLON_NATIVE_LUAU VM CPL3 host-compiled fixtures\n");
    bool failed=false;
    for(;;) {
        char line[GU_LINE_BYTES];
        if(en_line(line,GU_PROMPT_NATIVE_VM)<0) continue;
        double number=0;
        if(!std::strcmp(line,"run") || !std::strcmp(line,"save")) {
            if(run_fixture(nl_good,nl_good_end,&number)) { failed=true; continue; }
            char result[64];
            int n=std::snprintf(result,sizeof(result),"%.17g",number);
            if(n<=0 || size_t(n)>=sizeof(result)) en_exit(1);
            say(result); say("\n");
            if(!std::strcmp(line,"save")) {
                if(!native_request(EI_BEGIN,"",nullptr) || !native_request(EI_WRITE,"native-luau-result",result) ||
                   !native_request(EI_SEAL,"",nullptr)) en_exit(1);
                say("sealed native Luau result\n");
            }
        } else if(!std::strcmp(line,"read")) {
            if(!native_request(EI_READ,"native-luau-result",nullptr)) say("no published result\n");
        } else if(!std::strcmp(line,"fail")) {
            if(!run_fixture(nl_fail,nl_fail_end,&number)) en_exit(1);
            failed=true;
        } else if(!std::strcmp(line,"spin")) {
            if(!run_fixture(nl_spin,nl_spin_end,&number)) en_exit(1);
            failed=true;
        } else if(!std::strcmp(line,"oom")) {
            if(!run_fixture(nl_oom,nl_oom_end,&number)) en_exit(1);
            failed=true;
        } else if(!std::strcmp(line,"exit")) en_exit(failed?1:0);
        else say("run | save | read | fail | spin | oom | exit\n");
    }
#endif
}
