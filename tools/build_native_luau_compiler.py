#!/usr/bin/env python3
"""Build the pinned Luau compiler for the native single-image runtime."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess

p=argparse.ArgumentParser(description=__doc__)
p.add_argument("--source",required=True,type=Path)
p.add_argument("--output",required=True,type=Path)
p.add_argument("--cxx",default="c++")
a=p.parse_args()
src=a.source.resolve()
out=a.output.resolve()
out.parent.mkdir(parents=True,exist_ok=True)
parts=("Ast","Bytecode","Common","Compiler")
files=[(part,file) for part in parts for file in sorted((src/part/"src").glob("*.cpp"))
       if file.name not in ("TimeTrace.cpp","BytecodeWire.cpp")]
flags=["-std=c++17","-O2","-U_FORTIFY_SOURCE","-DNDEBUG","-fno-pie","-fno-gnu-unique","-fno-threadsafe-statics",
       "-fexceptions","-fno-stack-protector","-fno-ident","-ffunction-sections","-fdata-sections",
       "-mno-red-zone","-fasynchronous-unwind-tables","-march=x86-64"]
flags+=[f"-ffile-prefix-map={src}=luau-0.748"]
flags+=["-I"+str(src/part/"include") for part in parts]
def build(pair):
    part,file=pair
    path=out.parent/("native-cc-"+part+"-"+file.stem+".o")
    subprocess.run([a.cxx,*flags,"-c",str(file),"-o",str(path)],check=True)
    return path
with ThreadPoolExecutor(max_workers=6) as pool:
    objects=list(pool.map(build,files))
out.unlink(missing_ok=True)
subprocess.run(["ar","rcsD",str(out),*map(str,objects)],check=True)
