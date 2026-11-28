// Shared Luau package loader, included in the guest's private namespace.
// Adapter must define package_exchange and package_depth before inclusion.
// The controller, not this loader, assigns verified package views.
static char pkg_base_key, pkg_cache_key, pkg_loading;
const char* package_status(int rc) {
    static const char* const names[]={"OK","IO","FORMAT","PATH","MISSING","EXISTS","KIND",
        "LIMIT","STATE","STOP","UNSUPPORTED","DENIED","STALE","PINNED"};
    return rc>=0 && size_t(rc)<sizeof(names)/sizeof(names[0])?names[rc]:"UNKNOWN";
}
unsigned resolve_package(lua_State* L,unsigned parent,const char* name,size_t n) {
    ei_request q{};
    ei_reply r{};
    q.op=EI_PACKAGE_RESOLVE; q.offset=parent;
    std::memcpy(q.path,name,n);
    if(!package_exchange(L,q,r)) luaL_error(L,"require: controller connection lost");
    if(r.rc) luaL_error(L,"require(%s): %s",name,package_status(r.rc));
    if(!r.value || r.value>PK_VIEWS) luaL_error(L,"require: invalid package handle");
    return unsigned(r.value);
}

struct PackageLoad {
    unsigned id;
    const char* request;
    const char* leaf;
    char* source=nullptr;
    char* program=nullptr;
    bool marked=false;
};
size_t fetch_module(lua_State* L,PackageLoad& load) {
    ei_request q{};
    ei_reply r{};
    q.op=EI_PACKAGE_READ; q.n=EI_DATA; q.bytes[0]=static_cast<unsigned char>(load.id);
    std::memcpy(q.path,load.leaf,std::strlen(load.leaf));
    size_t total=0;
    do {
        if(!package_exchange(L,q,r)) luaL_error(L,"require: controller connection lost");
        if(r.rc) luaL_error(L,"require(%s): %s",load.request,package_status(r.rc));
        if(!q.offset) {
            if(r.value>EI_SOURCE) luaL_error(L,"require: invalid entry length");
            if(!r.value) {
                // The controller has already verified the manifest and payload.
                // An installed non-entry helper may contain zero bytes.
                if(!*load.leaf || r.n) luaL_error(L,"require: invalid entry length");
                return 0;
            }
            total=size_t(r.value);
            load.source=static_cast<char*>(std::malloc(total));
            if(!load.source) luaL_error(L,"require: source memory exhausted");
        }
        if(r.value!=total || !r.n || r.n>total-q.offset)
            luaL_error(L,"require: entry length changed");
        std::memcpy(load.source+q.offset,r.bytes,r.n);
        q.offset+=r.n;
    } while(q.offset<total);
    if(std::memchr(load.source,0,total)) luaL_error(L,"require: expected NUL-free Luau source");
    return total;
}
char* compile_module(const char* source,size_t n,size_t& bytes) noexcept {
    try { return luau_compile(source,n,nullptr,&bytes); }
    catch(...) { return nullptr; }
}

int require_package(lua_State*);
int load_module(lua_State* L) {
    // Arguments: load context, cache table, already-interned cache key.
    auto& load=*static_cast<PackageLoad*>(lua_touserdata(L,1));
    lua_pushvalue(L,3);
    lua_pushlightuserdata(L,&pkg_loading);
    lua_rawset(L,2);
    load.marked=true;

    size_t n=fetch_module(L,load), bytes=0;
    load.program=compile_module(n?load.source:"",n,bytes);
    std::free(load.source); load.source=nullptr;
    if(!load.program || !bytes) luaL_error(L,"require: compiler failed");
    lua_newtable(L);
    int env=lua_gettop(L);
    lua_pushinteger(L,load.id);
    lua_pushcclosure(L,require_package,"require",1);
    lua_setfield(L,env,"require");
    lua_newtable(L);
    lua_rawgetp(L,LUA_REGISTRYINDEX,&pkg_base_key);
    lua_setfield(L,-2,"__index");
    lua_setreadonly(L,-1,true);
    lua_setmetatable(L,env);
    int rc=luau_load(L,load.request,load.program,bytes,env);
    std::free(load.program); load.program=nullptr;
    if(rc) lua_error(L);
    lua_call(L,0,1);
    if(lua_isnil(L,-1)) { lua_pop(L,1); lua_pushboolean(L,1); }
    lua_pushvalue(L,3); lua_pushvalue(L,-2); lua_rawset(L,2);
    return 1;
}
int require_package(lua_State* L) {
    luaL_checktype(L,1,LUA_TSTRING);
    size_t n=0;
    const char* request=luaL_checklstring(L,1,&n);
    const auto parent=static_cast<unsigned>(lua_tointeger(L,lua_upvalueindex(1)));
    if(std::memchr(request,0,n)) luaL_error(L,"require: invalid module name");
    unsigned id=parent;
    const char* leaf="";
    if(n>=2 && request[0]=='.' && request[1]=='/') {
        if(!parent || n<=2 || n>PK_FILE+2 || std::memchr(request+2,'/',n-2))
            luaL_error(L,"require: expected ./file.luau inside a package");
        leaf=request+2;
    } else {
        if(!n || n>PK_LABEL || std::memchr(request,'/',n)) luaL_error(L,"require: expected a package name");
        id=resolve_package(L,parent,request,n);
    }
    char key[PK_FILE+5];
    int len=std::snprintf(key,sizeof(key),"%u/%s",id,leaf);
    if(len<=0 || size_t(len)>=sizeof(key)) luaL_error(L,"require: invalid cache key");
    lua_settop(L,1);
    lua_rawgetp(L,LUA_REGISTRYINDEX,&pkg_cache_key);
    lua_pushlstring(L,key,size_t(len));
    lua_pushvalue(L,3); lua_rawget(L,2);
    if(!lua_isnil(L,-1)) {
        if(lua_islightuserdata(L,-1) && lua_touserdata(L,-1)==&pkg_loading)
            luaL_error(L,"require(%s): cyclic import",request);
        return 1;
    }
    lua_pop(L,1);
    auto& depth=package_depth(L);
    if(depth>=PK_VIEWS) luaL_error(L,"require: module nesting limit");
    PackageLoad load{id,request,leaf};
    lua_pushcfunction(L,load_module,"load verified module");
    lua_pushlightuserdata(L,&load);
    lua_pushvalue(L,2); lua_pushvalue(L,3);
    ++depth;
    int rc=lua_pcall(L,3,1,0);
    --depth;
    std::free(load.source);
    std::free(load.program);
    if(rc) {
        // The key is already interned, and replacement of this existing slot
        // does not allocate. Never leave a failed module marked as loading.
        if(load.marked) { lua_pushvalue(L,3); lua_pushnil(L); lua_rawset(L,2); }
        lua_error(L);
    }
    return 1;
}

void install_package_loader(lua_State* L) {
    lua_pushinteger(L,0);
    lua_pushcclosure(L,require_package,"require",1);
    lua_setglobal(L,"require");
    lua_newtable(L); lua_rawsetp(L,LUA_REGISTRYINDEX,&pkg_cache_key);
    // Imports receive language facilities, not ambient shell capabilities.
    // Runtime adapters install this after the standard libraries and print.
    static const char* const builtins[]={
        "_VERSION","assert","error","getmetatable","ipairs","next","pairs",
        "pcall","print","rawequal","rawget","rawlen","rawset","select","setmetatable",
        "tonumber","tostring","type","typeof","unpack","xpcall",
        "bit32","buffer","coroutine","math","string","table","utf8","vector"
    };
    lua_newtable(L);
    for(const char* name:builtins) {
        lua_getglobal(L,name);
        lua_setfield(L,-2,name);
    }
    lua_setreadonly(L,-1,true);
    lua_rawsetp(L,LUA_REGISTRYINDEX,&pkg_base_key);
}
