#!/usr/bin/env python3
"""Verify two versions of one dependency coexist and remain exact after reboot."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_packages import PROMPT, current
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from mkefs import build_image


def exercise(args, code, variables, sector):
    entries = {}
    def stage(name, ver, src, deps=(), helpers=None):
        files={"main.luau":src, **(helpers or {})}
        man=manifest(name,ver,"main.luau",files,deps)
        root=f"/work/inbox/{name}/{ver}/"
        entries.update({root+leaf:data for leaf,data in files.items()})
        entries[root+"manifest"]=man
        return (name,ver,hashlib.sha256(man).hexdigest())

    b1=stage("base","1",b"return 10")
    b2=stage("base","2",b"return 20")
    src=b'return {answer=require("./helper.luau")}'
    helper={"helper.luau":b'return require("base")+1'}
    d1=stage("calc","1",src,[b1],helper)
    d2=stage("calc","2",src,[b2],helper)
    stage("left","1",b'return require("calc").answer',[d1])
    stage("right","1",b'return require("calc").answer',[d2])
    stage("left","2",b"return 31")
    stage("left","bad",b'return require("calc")',[(d1[0],d1[1],"0"*64)])
    stage("left","gone",b'return require("calc")',[(d1[0],"9",d1[2])])
    stage("left","ambient",b'return require("calc")')
    legacy=stage("legacy","1",b"return 97",None)
    stage("left","old",b'return require("legacy")',[legacy])
    with tempfile.TemporaryDirectory(prefix="eid52-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        disk.write_bytes(build_image(480,entries))
        label=f"m52-{sector}"
        def load(s, expected, reverse=False):
            s.command("eid",PROMPT)
            if reverse: s.command('assert(require("right")==21)',PROMPT)
            expr='print(require("left"),require("right"),require("calc").answer)'
            s.command(expr,PROMPT,expected)
            s.command(":quit",TOP,b"no sealed draft")
        with boot(args,code,variables,root/"stage",disk,sector,label+"-stage") as s:
            for generation,name,ver,value in [(2,"base","1",b"10"),(3,"base","2",b"20"),
                                               (4,"calc","1",b"11"),(5,"calc","2",b"21"),
                                               (6,"left","1",b"11"),(7,"right","1",b"21"),
                                               (8,"legacy","1",b"97")]:
                expr=f'require("{name}")'+(".answer" if name=="calc" else "")+"=="+value.decode()
                s.command(f"install-checked {name} {ver} {expr}",TOP,
                          f"INSTALLED {name} {ver} generation={generation:04x}".encode())
            load(s,b"11\t21\t21\r\n")
            load(s,b"11\t21\t21\r\n",True)  # both versions enter one VM in either order
            for ver,rc in [("bad",b"02"),("gone",b"04"),("old",b"0a")]:
                s.command(f"install-checked left {ver}",TOP,b"REFUSED dependency rc="+rc)
            out=s.command("install-checked left ambient",TOP,b"REFUSED health")
            require(b"DENIED" in out,"undeclared dependency was not denied")
            s.command("remove calc 1",TOP,b"REFUSED dependency-pinned")
            s.command("remove base 1",TOP,b"REFUSED dependency-pinned")
            s.command("generation",TOP,b"generation 0008")
        gen,index=current(disk)
        require(gen==8 and not any(f"/pkg/left/{v}/manifest" in index for v in ["bad","gone","ambient","old"]),
                "failed versions published")
        with boot(args,code,variables,root/"cold",disk,sector,label+"-cold") as s:
            load(s,b"11\t21\t21\r\n",True)
            s.command('activate-checked calc 1 require("calc").answer==11',TOP,b"ACTIVATED calc 1 generation=0009")
            load(s,b"11\t21\t11\r\n")
            s.command('activate-checked calc 2 require("calc").answer==21',TOP,b"ACTIVATED calc 2 generation=000a")
            s.command('install-checked left 2 require("left")==31',TOP,b"INSTALLED left 2 generation=000b")
            s.command("remove calc 1",TOP,b"REFUSED dependency-pinned")  # inactive left v1 still retained
            s.command("remove left 1",TOP,b"REMOVED left 1 generation=000c")
            s.command("remove calc 1",TOP,b"REMOVED calc 1 generation=000d")
            s.command("remove base 1",TOP,b"REMOVED base 1 generation=000e")
        with boot(args,code,variables,root/"after",disk,sector,label+"-after") as s:
            load(s,b"31\t21\t21\r\n")
        print(f"Q35 exact dependencies {sector}: concurrent versions in one VM, pinned transitive imports,"
              " catalog switches and cold recovery, digest/missing/undeclared/legacy refusal, retained pin release PASS",
              flush=True)


def legacy_shell(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid52-old-shell-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        entries={}
        for name,deps in [("oldpkg",None),("strictpkg",[])]:
            files={"main.luau":b"return 85"}
            stem=f"/work/inbox/{name}/1/"
            entries[stem+"main.luau"]=files["main.luau"]
            entries[stem+"manifest"]=manifest(name,"1","main.luau",files,deps)
        disk.write_bytes(build_image(192,entries))
        with boot(args,code,variables,root/"old",disk,sector,f"m52-{sector}-old-shell") as s:
            s.command("install oldpkg 1",TOP,b"INSTALLED oldpkg 1")
            s.command("install strictpkg 1",TOP,b"INSTALLED strictpkg 1")
            s.command("eid",PROMPT)
            s.command('print(require("oldpkg"))',PROMPT,b"85\r\n")
            s.command('local ok,e=pcall(require,"strictpkg"); assert(not ok); print(e)',PROMPT,b"UNSUPPORTED")
            s.command(":quit",TOP,b"no sealed draft")
        print(f"Q35 previous M51 shell {sector}: legacy packages run; strict packages refused on the old IPC PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--legacy-shell",action="store_true")
    p.add_argument("--native",action="store_true",help="test the native Luau profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT=b"luau> "
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-recode"
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(legacy_shell if args.legacy_shell else exercise,args,code,variables,w) for w in (512,4096)]:
            job.result()


if __name__=="__main__":
    main()
