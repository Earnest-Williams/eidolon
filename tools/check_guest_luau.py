#!/usr/bin/env python3
"""Compile serial-entered source inside Eidolon and run it after a cold reopen."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import tempfile
import subprocess

from check_boot import firmware
from check_guest_worker import TOP, boot, command
from check_trial import require
from inspect_efs import evaluate, export
from mkefs import build_image

PROMPT=b"eid> "


def exercise(args,code,variables,logical):
    with tempfile.TemporaryDirectory(prefix=f"eid40-{logical}-") as d:
        root=Path(d)
        image=root/"fs.raw"
        deep=lambda n: b"print("+b"("*n+b"42"+b")"*n+b")\n"
        initial=build_image(192,{"/system/keep":b"baseline","/work/deep-ok.luau":deep(900),
                                 "/work/deep-limit.luau":deep(1000)},["/work"],recycle_pins=True)
        image.write_bytes(initial)
        # Chosen after the built EFI exists; the serial script isn't baked into it.
        tag=logical+17
        source=(f'local n: number = {tag}\n'
                'n += 9\nfs.begin()\nfs.write("result", tostring(n*n))\nfs.seal()\nprint(n*n)\n')
        payload=source.encode()+b"--"+b"Z"*4094+b"Y"*4096+b"W"*1003
        result=str((tag+9)**2).encode()
        with boot(args,code,variables,root/"live",image,logical,f"m41-{logical}-live") as s:
            s.command("eid",PROMPT,b"EIDOLON_LUAU_READY")
            s.command('local n: number=40; n += 2; print(n)',PROMPT,b"42\r\n")
            s.command('assert(fs.commit == nil and type(require) == "function" and os == nil and io == nil)',PROMPT)
            s.command('fs.read("/system/keep")',PROMPT,b"DENIED")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            require(image.read_bytes()==initial,"denied operation changed disk")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("failed","timer"); fs.seal()',PROMPT)
            s.command('while true do end',PROMPT,b"execution deadline exceeded")
            s.command('print("still alive")',PROMPT,b"still alive")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==initial,"soft deadline changed disk")

            s.command("eid",PROMPT)
            s.command(":run deep-ok.luau",PROMPT,b"42\r\n")
            s.command(":run deep-limit.luau",PROMPT,b"Exceeded allowed recursion depth")
            s.command('print("parser recovered")',PROMPT,b"parser recovered")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("failed","output"); fs.seal()',PROMPT)
            s.command('print(string.rep("q",80000))',PROMPT,b"output budget exceeded")
            s.command('print("output recovered")',PROMPT,b"output recovered")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==initial,"output cap failure changed disk")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("failed","lua error"); fs.seal(); error("rollback")',PROMPT,b"rollback")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==initial,"Luau error changed disk")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("failed","bad syntax"); fs.seal()',PROMPT)
            s.command("local =",PROMPT,b"Expected")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==initial,"compiler error changed disk")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("failed","memory"); fs.seal()',PROMPT)
            s.command('local s = string.rep("Q", 48*1024*1024)',PROMPT,b"memory")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==initial,"out of memory left a disk write")

            s.command("eid",PROMPT)
            s.command('fs.begin(); fs.write("unpublished.luau","print(12345)"); fs.seal()',PROMPT)
            s.command(":run unpublished.luau",PROMPT,b"stored script: MISSING")
            s.command(":quit",TOP,b"EIDOLON_GUEST_REVOKED runtime-error")
            require(image.read_bytes()==initial,"unpublished script made visible")

            s.command("eid",PROMPT)
            literal=json.dumps(source)
            s.command(f'fs.begin(); fs.write("answer.luau", {literal})',PROMPT)
            s.command(f'fs.write_at("answer.luau", {len(source)}, "--"..string.rep("Z",4094))',PROMPT)
            s.command(f'fs.write_at("answer.luau", {len(source)+4096}, string.rep("Y",4096))',PROMPT)
            s.command(f'fs.write_at("answer.luau", {len(source)+8192}, string.rep("W",1003))',PROMPT)
            s.command(f'assert(fs.stat("answer.luau").size=={len(payload)})',PROMPT)
            s.command('fs.seal()',PROMPT)
            s.command('local ok=pcall(fs.write_at,"answer.luau",0,"BAD"); assert(not ok)',PROMPT)
            s.command('if true then',b"...> ")
            s.command('  print("continued")',b"...> ")
            s.command('end',PROMPT,b"continued")
            s.command('if true then',b"...> ")
            s.command(':cancel',PROMPT)
            require(len(s.command('for i=1,5000 do print(i) end',PROMPT,b"5000\r\n").splitlines())==5001,
                    "5000-line output was lost")
            for k in range(3):
                ch=chr(ord('x')+k)
                out=s.command(f'print(string.rep("{ch}",25000))',PROMPT)
                require(out==ch.encode()*25000+b"\r\n"+PROMPT,"output did not reset")
            if logical==512:
                for _ in range(2050): s.command("x=1",PROMPT)
            s.command('local ok=pcall(print,string.rep("m",80000)); assert(not ok)',PROMPT)
            s.command('print("draft survived")',PROMPT,b"draft survived")
            s.command(":quit",TOP,b"EIDOLON_GUEST_DRAFT_READY")
            require(image.read_bytes()==initial,"seal changed disk")
            s.command("commit",TOP,b"EIDOLON_GUEST_PUBLISHED generation=0002")
            s.command("reboot",TOP,b"EIDOLON_GUEST_READY")
            s.command("eid",PROMPT,b"EIDOLON_LUAU_READY")
            s.command(":run answer.luau",PROMPT,result+b"\r\n")
            s.command(":quit",TOP,b"EIDOLON_GUEST_DRAFT_READY")
            s.command("commit",TOP,b"EIDOLON_GUEST_PUBLISHED generation=0003")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,f"m41-{logical}-cold") as s:
            s.command("eid",PROMPT,b"EIDOLON_LUAU_READY")
            s.command('fs.read("result")',PROMPT,result+b"\r\n")
            s.command('local ok=pcall(fs.read,"failed"); assert(not ok)',PROMPT)
            s.command(":run answer.luau",PROMPT,result+b"\r\n")
            s.command(":quit",TOP,b"EIDOLON_GUEST_DRAFT_READY")
            s.command("discard",TOP,b"draft discarded")
        require(image.read_bytes()==before,"cold verification modified the stored generation")
        with image.open("rb") as f:
            report=evaluate(f)
            require(report["selected"]==3 and not report["pin_quarantine"],"filesystem mount")
            images=next(b["files"] for b in report["banks"] if b.get("valid") and b["generation"]==3)
            for leaf,want in (("answer.luau",payload),("result",result)):
                dest=root/f"export-{leaf}"
                export(f,images["/work/"+leaf],dest)
                require(dest.read_bytes()==want,"independent file export mismatch")
            require("/work/failed" not in images,"failed draft persisted")
        print(f"Q35 native Luau {logical}: long REPL, stack/parser limits, write_at, warm and cold persistence PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    p.add_argument("--memory",type=int,default=512)
    p.add_argument("--console",type=Path,help="use an existing disposable image with interactive serial I/O")
    args=p.parse_args()
    args.selector="guest-luau"
    code,variables=firmware()
    if args.console:
        if args.console.is_symlink() or not args.console.is_file():
            p.error("interactive mode requires a regular, disposable image file")
        with tempfile.TemporaryDirectory(prefix="eid40-console-") as d:
            cmd=command(args,code,variables,Path(d)/"guest",args.console.resolve(),args.only or 512)
            try: raise SystemExit(subprocess.call(cmd))
            except KeyboardInterrupt: raise SystemExit(130)
    widths=[args.only] if args.only else (512,4096)
    with ThreadPoolExecutor(max_workers=2) as pool:
        for j in [pool.submit(exercise,args,code,variables,w) for w in widths]: j.result()


if __name__=="__main__":
    main()
