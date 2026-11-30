#!/usr/bin/env python3
"""Compile the pinned VM, excluding the host clock implementation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess


# Per-file renames route the pinned VM's libc time calls to Eidolon's own
# implementations in guest/native_luau_lib.c instead of musl's, which would
# reach for time zone files and Linux system calls.
PLATFORM={
    "lmathlib.cpp":["-Dtime=eid_seed_time","-Dclock=eid_seed_clock"],
    "loslib.cpp":["-Dtime=eid_os_time","-Dlua_clock=eid_os_clock","-Dgmtime_r=eid_gmtime_r",
                  "-Dlocaltime_r=eid_localtime_r","-Dstrftime=eid_strftime","-Ddifftime=eid_difftime"],
}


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
        platform=PLATFORM.get(path.name,[])
        subprocess.run([a.cxx,*flags,*platform,"-c",str(path),"-o",str(out)],check=True)
        return out
    with ThreadPoolExecutor(max_workers=6) as pool:
        objs=list(pool.map(build,files))
    if target.exists():
        target.unlink()
    subprocess.run([a.ar,"rcsD",str(target),*map(str,objs)],check=True)


if __name__=="__main__":
    main()
