#!/usr/bin/env python3
"""Compile the pinned VM, excluding the host clock implementation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source",required=True,type=Path)
    p.add_argument("--output",required=True,type=Path)
    p.add_argument("--cxx",default="c++")
    p.add_argument("--ar",default="ar")
    a=p.parse_args()
    root=a.source.resolve()
    target=a.output.resolve()
    target.parent.mkdir(parents=True,exist_ok=True)
    parts=("VM","Common","Bytecode")
    files=sorted(x for x in (root/"VM"/"src").glob("*.cpp") if x.name!="lperf.cpp")
    files.append(root/"Common"/"src"/"BytecodeWire.cpp")
    flags=["-std=c++17","-O2","-U_FORTIFY_SOURCE","-DNDEBUG","-DLUA_USE_LONGJMP=1","-fno-builtin",
           "-fno-exceptions","-fno-rtti","-fno-threadsafe-statics","-fno-pie",
           "-fno-stack-protector","-fno-unwind-tables","-fno-asynchronous-unwind-tables",
           "-ffunction-sections","-fdata-sections","-mno-red-zone","-march=x86-64",
           "-fno-ident","-fno-gnu-unique"]
    flags += ["-I"+str(root/part/"include") for part in parts]
    def build(path):
        out=target.parent/(path.parent.parent.name+"-"+path.stem+".o")
        platform=["-Dtime=eid_seed_time","-Dclock=eid_seed_clock"] if path.name=="lmathlib.cpp" else []
        subprocess.run([a.cxx,*flags,*platform,"-c",str(path),"-o",str(out)],check=True)
        return out
    with ThreadPoolExecutor(max_workers=6) as pool:
        objs=list(pool.map(build,files))
    if target.exists():
        target.unlink()
    subprocess.run([a.ar,"rcsD",str(target),*map(str,objs)],check=True)


if __name__=="__main__":
    main()
