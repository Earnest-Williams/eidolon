#!/usr/bin/env python3
"""End-to-end, native Q35 package install, require, rollback and power-cut test."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import evaluate, export
from mkefs import BLOCK, build_image

PROMPT = b"eid> "


def inbox(ver, files, manifest_files=None, name="mathlib"):
    raw = manifest(name, ver, "main.luau", manifest_files or files)
    base = f"/work/inbox/{name}/{ver}/"
    return {base+"manifest":raw, **{base+k:v for k,v in files.items()}}


def current(image):
    with image.open("rb") as f:
        report=evaluate(f)
    require(report["selected"] is not None,"inspector did not select a generation")
    bank=next(b for b in report["banks"] if b.get("valid") and b["generation"]==report["selected"])
    return report["selected"],bank["files"]


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid42-{logical}-") as d:
        root=Path(d)
        image=root/"fs.raw"
        snippet=b'runs=(runs or 0)+1\nreturn {answer=42, version="1.0", runs=runs}\n'
        v1={"main.luau":snippet+b"--"+b"q"*9000, "readme":b"first version\n"}
        v2={"main.luau":b'return {answer=84, version="2.0"}\n', "readme":b"second version\n"}
        bad={"main.luau":v2["main.luau"],"readme":b"tampered bytes!"}
        intended={**bad,"readme":b"expected bytes!"}
        broken={"main.luau":b"local =\n"}
        cycle={"main.luau":b'return require("mathlib")\n'}
        addon={"main.luau":b'return require("mathlib").answer + 1\n'}
        seed={"/system/keep":b"baseline"}
        seed.update(inbox("1",addon,name="addon"))
        seed.update(inbox("2.0",v2))
        seed.update(inbox("badhash",bad,intended))
        seed.update(inbox("broken",broken))
        seed.update(inbox("cycle",cycle))
        image.write_bytes(build_image(224,seed,["/work"],recycle_pins=True))
        good_manifest=manifest("mathlib","1.0","main.luau",v1)
        prefix=f"m42-{logical}"+("-cut" if args.power_cut else "")
        def check_entry(s, answer):
            s.command("eid",PROMPT,b"EIDOLON_LUAU_READY")
            s.command(f'print(require("mathlib").answer)',PROMPT,str(answer).encode()+b"\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        with boot(args,code,variables,root/"stage",image,logical,prefix+"-stage") as s:
            s.command("eid",PROMPT,b"EIDOLON_LUAU_READY")
            s.command('local ok=pcall(require,"mathlib"); assert(not ok)',PROMPT)
            s.command('fs.begin(); fs.mkdir("inbox/mathlib/1.0")',PROMPT)
            s.command(f'fs.write("inbox/mathlib/1.0/main.luau",{json.dumps(snippet.decode())})',PROMPT)
            s.command(f'fs.write_at("inbox/mathlib/1.0/main.luau",{len(snippet)},"--"..string.rep("q",3000))',PROMPT)
            s.command(f'fs.write_at("inbox/mathlib/1.0/main.luau",{len(snippet)+3002},string.rep("q",3000))',PROMPT)
            s.command(f'fs.write_at("inbox/mathlib/1.0/main.luau",{len(snippet)+6002},string.rep("q",3000))',PROMPT)
            s.command(f'fs.write("inbox/mathlib/1.0/readme",{json.dumps(v1["readme"].decode())})',PROMPT)
            s.command('fs.write("inbox/mathlib/1.0/extra","not in manifest")',PROMPT)
            # Manifest exceeds one serial line, not one 4 KiB request.
            for at in range(0,len(good_manifest),90):
                chunk=json.dumps(good_manifest[at:at+90].decode())
                s.command(f'fs.write_at("inbox/mathlib/1.0/manifest",{at},{chunk})',PROMPT)
            s.command('local ok=pcall(fs.write,"/pkg/.catalog","x"); assert(not ok)',PROMPT)
            s.command('local ok=pcall(require,"mathlib"); assert(not ok)',PROMPT)
            s.command('fs.seal()',PROMPT)
            s.command(":quit",TOP,b"EIDOLON_GUEST_DRAFT_READY")
            s.command("install mathlib 1.0",TOP,b"worker-draft-pending")
            s.command("commit",TOP,b"EIDOLON_GUEST_PUBLISHED generation=0002")
            s.command("eid",PROMPT)
            s.command('local ok=pcall(require,"mathlib"); assert(not ok)',PROMPT)
            s.command(":quit",TOP,b"no sealed draft")
            s.command("install mathlib 1.0",TOP,b"EIDOLON_PKG_INSTALLED mathlib 1.0 generation=0003")
            baseline=image.read_bytes()
            s.command("install mathlib 1.0",TOP,b"immutable-version")
            s.command("activate mathlib 1.0",TOP,b"EIDOLON_PKG_ACTIVATED mathlib 1.0 generation=0003")
            s.command("install mathlib badhash",TOP,b"payload-hash")
            s.command("install mathlib ../2.0",TOP,b"identifier")
            require(image.read_bytes()==baseline,"refusal or no-op reactivation wrote storage")
            s.command("reboot",TOP,b"EIDOLON_GUEST_READY")
            s.command("eid",PROMPT)
            s.command('local a=require("mathlib"); assert(a==require("mathlib") and a.runs==1 and runs==nil); print(a.answer)',PROMPT,b"42\r\n")
            s.command('local ok=pcall(require,"/pkg/mathlib/1.0/main.luau"); assert(not ok)',PROMPT)
            s.command('local ok=pcall(fs.read,"/pkg/mathlib/1.0/main.luau"); assert(not ok)',PROMPT)
            s.command(":quit",TOP,b"no sealed draft")
            if args.power_cut:
                s.command("installcut mathlib 2.0",b"EIDOLON_PKG_CUT pre-publication")
                s.vm.kill()
                s.vm.wait(timeout=5)
        require(current(image)[0]==3,"staged package image did not retain generation 3")
        with boot(args,code,variables,root/"upgrade",image,logical,prefix+"-upgrade") as s:
            check_entry(s,42)
            s.command("install mathlib 2.0",TOP,b"EIDOLON_PKG_INSTALLED mathlib 2.0 generation=0004")
            check_entry(s,84)
            s.command("install mathlib broken",TOP,b"EIDOLON_PKG_INSTALLED mathlib broken generation=0005")
            s.command("eid",PROMPT)
            s.command('local ok,e=pcall(require,"mathlib"); assert(not ok); print(e)',PROMPT,b"Expected")
            s.command(":quit",TOP,b"no sealed draft")
            s.command("install mathlib cycle",TOP,b"EIDOLON_PKG_INSTALLED mathlib cycle generation=0006")
            s.command("eid",PROMPT)
            s.command('local ok,e=pcall(require,"mathlib"); assert(not ok); print(e)',PROMPT,b"cyclic import")
            s.command('local ok,e=pcall(require,"mathlib"); assert(not ok); print(e)',PROMPT,b"cyclic import")
            s.command(":quit",TOP,b"no sealed draft")
            s.command("activate mathlib 2.0",TOP,b"EIDOLON_PKG_ACTIVATED mathlib 2.0 generation=0007")
            s.command("install addon 1",TOP,b"EIDOLON_PKG_INSTALLED addon 1 generation=0008")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,prefix+"-cold") as s:
            check_entry(s,84)
            s.command("eid",PROMPT)
            s.command('assert(require("addon")==85); print(85)',PROMPT,b"85\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        require(image.read_bytes()==before,"cold require wrote storage")
        generation,files=current(image)
        require(generation==8 and "/pkg/mathlib/badhash/main.luau" not in files and
                "/pkg/mathlib/1.0/extra" not in files,"publication selected bad or unlisted files")
        expected={"/pkg/mathlib/1.0/main.luau":v1["main.luau"],
                  "/pkg/mathlib/1.0/readme":v1["readme"],
                  "/pkg/mathlib/2.0/main.luau":v2["main.luau"],
                  "/pkg/.catalog":b"EIDCAT1\naddon 1 "+hashlib.sha256(manifest("addon","1","main.luau",addon)).hexdigest().encode()+b"\n"+
                     b"mathlib 2.0 "+hashlib.sha256(manifest("mathlib","2.0","main.luau",v2)).hexdigest().encode()+b"\n"}
        with image.open("rb") as f:
            for i,(path,want) in enumerate(expected.items()):
                dest=root/f"export-{i}"
                export(f,files[path],dest)
                require(dest.read_bytes()==want,f"independent export differs: {path}")
        # Damage the active entry's data, not its metadata, on a disposable copy.
        target=files["/pkg/mathlib/2.0/main.luau"]["extents"][0][2]*BLOCK
        damaged=root/"damaged.raw"
        raw=bytearray(before)
        raw[target]^=1
        damaged.write_bytes(raw)
        with boot(args,code,variables,root/"damaged",damaged,logical,prefix+"-damaged") as s:
            s.command("eid",PROMPT)
            s.command('local ok,e=pcall(require,"mathlib"); assert(not ok); print(e)',PROMPT,b"FORMAT")
            s.command(":quit",TOP,b"no sealed draft")
        require(damaged.read_bytes()==raw,"failed lookup modified damaged image")
        cut=", process killed before publication" if args.power_cut else ""
        print(f"Q35 packages {logical}: guest staging, verified atomic install, catalog-only require, rollback and cold recovery{cut} PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    p.add_argument("--power-cut",action="store_true")
    args=p.parse_args()
    args.selector="guest-luau"
    code,variables=firmware()
    widths=[args.only] if args.only else [512,4096]
    with ThreadPoolExecutor(max_workers=2) as pool:
        for j in [pool.submit(exercise,args,code,variables,w) for w in widths]:
            j.result()


if __name__=="__main__":
    main()
