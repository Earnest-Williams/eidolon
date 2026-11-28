#!/usr/bin/env python3
"""List unresolved native-runtime imports in the pinned Luau components."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

VM_PROBE = r'''
#include "lua.h"
extern "C" void *vm_allocator(void *, void *, size_t, size_t);
extern const char fixture_bytes[];
extern const unsigned fixture_length;
int fixture_main() {
    lua_State *L=lua_newstate(vm_allocator,nullptr);
    if(!L) return 1;
    int rc=luau_load(L,"fixture",fixture_bytes,fixture_length,0);
    if(!rc) rc=lua_pcall(L,0,1,0);
    if(!rc) rc=lua_tonumber(L,-1)!=42;
    lua_close(L);
    return rc;
}
'''


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--luau",type=Path,required=True)
    p.add_argument("--guest-object",type=Path,required=True)
    p.add_argument("--cxx",default=os.environ.get("CXX","c++"))
    p.add_argument("--native-elf",type=Path,help="also report exact symbols already available in this ELF")
    a=p.parse_args()
    provided=set()
    if a.native_elf:
        for line in subprocess.check_output(["nm","-g","--defined-only",str(a.native_elf)],text=True).splitlines():
            if line.split(): provided.add(line.split()[-1])
    release=a.luau/"build/release"
    common=release/"libluaucommon.a"
    vm=a.luau/"build/eid-guest/libluauvm.a"
    with tempfile.TemporaryDirectory(prefix="eid54-imports-") as d:
        d=Path(d)
        source=d/"vm.cpp"
        source.write_text(VM_PROBE)
        subprocess.run([a.cxx,"-std=c++17","-ffreestanding","-I",str(a.luau/"VM/include"),
                        "-c",str(source),"-o",str(d/"vm.o")],check=True)
        for title,objects,ignore in [
            ("VM-only: allocate, load compiled chunk, pcall, read number, close",
             [d/"vm.o",vm,common],{"fixture_bytes","fixture_length","vm_allocator"}),
            ("Existing compile-from-source guest: shell plus compiler and VM",
             [a.guest_object,*(release/f"libluau{x}.a" for x in ("compiler","ast","bytecode")),vm,common],
             set())]:
            out=d/"closure.o"
            subprocess.run(["ld","-r","-o",str(out),*map(str,objects)],check=True)
            result=subprocess.check_output(["nm","-u",str(out)],text=True)
            names={line.split()[-1] for line in result.splitlines() if line.strip()}
            names-=ignore|{"_GLOBAL_OFFSET_TABLE_"}
            print(f"{title}\n{len(names)} unresolved symbols before linking a runtime:")
            for name in sorted(names):
                print(f"  {name}"+(" [defined by native fixture]" if name in provided else ""))
            print()


if __name__=="__main__":
    main()
