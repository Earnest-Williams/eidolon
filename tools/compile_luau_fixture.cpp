#include "luacode.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    std::ifstream in(argv[1],std::ios::binary);
    if(!in) return 2;
    const std::string text{std::istreambuf_iterator<char>(in),{}};
    size_t n=0;
    char* b=luau_compile(text.data(),text.size(),nullptr,&n);
    if(!b || !n || !b[0]) {
        if(b && n>1) std::fprintf(stderr,"%.*s\n",int(n-1),b+1);
        std::free(b); return 1;
    }
    FILE* out=std::fopen(argv[2],"wb");
    if(!out) { std::free(b); return 2; }
    bool ok=std::fwrite(b,1,n,out)==n;
    ok=std::fclose(out)==0 && ok;
    std::free(b); return ok?0:2;
}
