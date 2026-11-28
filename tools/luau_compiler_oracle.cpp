// Host oracle for the bounded native compiler conformance corpus.
#include "lua.h"
#include "lualib.h"
#include "luacode.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
static void report(const char* tag,const char* bytes,size_t len) {
    std::printf("%s ",tag);
    for(size_t i=0;i<len;i++) std::printf("%02x",(unsigned char)bytes[i]);
    std::putchar('\n');
}
static void bind(lua_State* L,const char* name,lua_CFunction entry) {
    lua_pushcfunction(L,entry,name);
    lua_pushstring(L,name);
    lua_call(L,1,0);
}
int main() {
    size_t n=0;
    while(std::cin>>n) {
        if(n>65536 || std::cin.get()!='\n') return 2;
        std::string source(n,'\0');
        if(!std::cin.read(source.data(),n)) return 2;
        size_t bytes=0;
        char* program=luau_compile(source.data(),source.size(),nullptr,&bytes);
        if(!program || !bytes) { std::free(program); return 3; }
        if(!program[0]) {
            report("compile",program+1,bytes-1);
            std::free(program);
            continue;
        }
        lua_State* L=luaL_newstate();
        if(!L) { std::free(program); return 3; }
        bind(L,"",luaopen_base);
        bind(L,"math",luaopen_math);
        bind(L,"string",luaopen_string);
        bind(L,"table",luaopen_table);
        luaL_sandbox(L);
        int rc=luau_load(L,"=native",program,bytes,0);
        std::free(program);
        if(!rc) rc=lua_pcall(L,0,1,0);
        size_t len=0;
        const char* result=lua_tolstring(L,-1,&len);
        report(rc?"runtime":"ok",result?result:"",result?len:0);
        lua_close(L);
    }
    return std::cin.eof()?0:2;
}
