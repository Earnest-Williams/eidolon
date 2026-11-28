#!/usr/bin/env python3
"""Read-only installed-version discovery and retirement explanations in QEMU."""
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
    staged = {}
    def stage(name, version, src, deps=None):
        files = {"main.luau": src}
        meta = manifest(name, version, "main.luau", files, deps)
        base = f"/work/inbox/{name}/{version}/"
        staged[base+"main.luau"] = src
        staged[base+"manifest"] = meta
        return (name, version, hashlib.sha256(meta).hexdigest())

    lib1=stage("lib","1",b"return 11",[])
    stage("lib","2",b"return 22",[])
    stage("alpha","1",b'return require("lib")',[lib1])
    stage("alpha","2",b"return 33",[])
    stage("beta","1",b'return require("lib")',[lib1])
    stage("beta","2",b"return 44",[])
    stage("legacy","1",b"return 55")
    with tempfile.TemporaryDirectory(prefix="eid53-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        disk.write_bytes(build_image(320,staged))
        label=f"m53-{sector}"
        def inspect(s, cmd, *contains, excludes=()):
            out=s.command(cmd,TOP,b"EIDOLON_PKG_INSPECT_OK")
            for val in contains: require(val in out,repr(out))
            for val in excludes: require(val not in out,repr(out))
        with boot(args,code,variables,root/"stage",disk,sector,label+"-stage") as s:
            inspect(s,"pkg list",b"no installed versions")
            for name,ver,value in [("lib","1",11),("lib","2",22),("alpha","1",11),("alpha","2",33),
                                   ("beta","1",11),("legacy","1",55)]:
                s.command(f'install-checked {name} {ver} require("{name}")=={value}',TOP,b"INSTALLED")
            inspect(s,"pkg list",b"alpha 1 retained EIDPKG2",b"alpha 2 active EIDPKG2",
                    b"lib 1 retained EIDPKG2",b"lib 2 active EIDPKG2",b"legacy 1 active EIDPKG1",
                    excludes=(b"beta 2 ",))
            inspect(s,"pkg show beta 1",b"beta 1 active EIDPKG2 entry=main.luau",
                    f"pins lib 1 sha256={lib1[2]}".encode())
            inspect(s,"pkg why lib 1",b"pinned by alpha 1 retained",b"pinned by beta 1 active")
            inspect(s,"pkg why lib 2",b"lib 2 active",b"no installed dependents")
            s.command("pkg show beta 2",TOP,b"EIDOLON_PKG_INSPECT_REFUSED rc=04")
            s.command("pkg show beta 1 extra",TOP,b"EIDOLON_PKG_INSPECT_REFUSED rc=03")
            s.command("remove lib 1",TOP,b"dependency-pinned by alpha 1 retained")
            s.command("remove lib 2",TOP,b"active-version")
            # Inspection gets the committed generation, even with a sealed draft.
            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("unsaved","draft"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            inspect(s,"pkg list",b"committed generation=0007")
            s.command("discard",TOP,b"draft discarded")
            s.command("generation",TOP,b"generation 0007")
        gen,index=current(disk)
        require(gen==7 and "/work/unsaved" not in index,"inspection published a draft")
        with boot(args,code,variables,root/"cold",disk,sector,label+"-cold") as s:
            inspect(s,"pkg why lib 1",b"pinned by alpha 1 retained",b"pinned by beta 1 active")
            s.command("remove alpha 1",TOP,b"REMOVED alpha 1")
            s.command("remove lib 1",TOP,b"dependency-pinned by beta 1 active")
            s.command('install-checked beta 2 require("beta")==44',TOP,b"INSTALLED beta 2")
            s.command("remove beta 1",TOP,b"REMOVED beta 1")
            inspect(s,"pkg why lib 1",b"no installed dependents")
            s.command("remove lib 1",TOP,b"REMOVED lib 1")
            inspect(s,"pkg list",b"lib 2 active",excludes=(b"lib 1 ",b"alpha 1 ",b"beta 1 "))
        # A structurally valid catalog row with a wrong hash is not a
        # verified active version. Do not report success or an empty list.
        bad=root/"bad.raw"
        meta=manifest("lib","1","main.luau",{"main.luau":b"return 11"},[])
        bad.write_bytes(build_image(160,{"/pkg/.catalog":b"EIDCAT1\nlib 1 "+b"0"*64+b"\n",
                                        "/pkg/lib/1/manifest":meta}))
        with boot(args,code,variables,root/"bad",bad,sector,label+"-bad") as s:
            for cmd in ["pkg list","pkg show lib 1","pkg why lib 1"]:
                out=s.command(cmd,TOP,b"EIDOLON_PKG_INSPECT_REFUSED rc=02")
                require(b"INSPECT_OK" not in out,repr(out))
            s.command("generation",TOP,b"generation 0001")
        print(f"Q35 package inspection {sector}: installed/active views, exact digests, active and retained blockers,"
              " cold read, draft preservation, retirement and corrupt catalog refusal PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--native",action="store_true",help="test the native Luau profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT=b"luau> "
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-recode"
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in (512,4096)]:
            job.result()


if __name__=="__main__":
    main()
