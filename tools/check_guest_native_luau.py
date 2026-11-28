#!/usr/bin/env python3
"""Verify actual Luau execution without a Linux personality."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import tempfile

from check_boot import firmware
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROMPT=b"luau-native> "
READY=b"EIDOLON_NATIVE_LUAU VM CPL3 host-compiled fixtures"


def exercise(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid55-") as tmp:
        root=Path(tmp)
        img=root/"state.raw"
        img.write_bytes(build_image(160,{},["/work"]))
        label=f"m55-{sector}"
        with boot(args,code,variables,root/"live",img,sector,label+"-live") as s:
            s.command("eid",PROMPT,READY)
            s.command("run",PROMPT,b"42\r\n")
            s.command("save",PROMPT,b"sealed native Luau result")
            s.command("fail",PROMPT,b"fixture failure")
            s.command("run",PROMPT,b"42\r\n")
            s.command("exit",TOP,b"REVOKED runtime-error")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("generation",TOP,b"generation 0001")
            s.command("eid",PROMPT,READY)
            s.command("save",PROMPT,b"sealed native Luau result")
            s.command("spin",PROMPT,b"native Luau deadline")
            s.command("exit",TOP,b"REVOKED runtime-error")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("eid",PROMPT,READY)
            s.command("save",PROMPT,b"sealed native Luau result")
            s.command("oom",PROMPT,b"not enough memory")
            s.command("run",PROMPT,b"42\r\n")
            s.command("exit",TOP,b"REVOKED runtime-error")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("eid",PROMPT,READY)
            for _ in range(15):
                s.command("run",PROMPT,b"42\r\n")
            s.command("save",PROMPT,b"sealed native Luau result")
            s.command("exit",TOP,b"DRAFT_READY")
            s.command("generation",TOP,b"generation 0001")
            s.command("commit",TOP,b"PUBLISHED generation=0002")
        gen,index=current(img)
        require(gen==2 and "/work/native-luau-result" in index,"missing durable result")
        with boot(args,code,variables,root/"cold",img,sector,label+"-cold") as s:
            s.command("eid",PROMPT,READY)
            s.command("read",PROMPT,b"42\r\n")
            s.command("run",PROMPT,b"42\r\n")
            s.command("exit",TOP,b"no sealed draft")
        print(f"Q35 native Luau {sector}: real VM math/format/closure/iteration, protected error, soft deadline, allocation refusal,"
              " revoked drafts and cold result PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    args.selector="guest-native-luau"
    elf=args.build_dir/"guest/native-luau.elf"
    headers=subprocess.check_output(["readelf","-lW",str(elf)],text=True)
    require(not any(x in headers for x in ("INTERP","DYNAMIC","TLS","RWE")),"unexpected ELF segment")
    require(not subprocess.check_output(["nm","-u",str(elf)],text=True).strip(),"unresolved ELF import")
    instr=subprocess.check_output(["objdump","-d","-j",".text",str(elf)],text=True)
    for line in instr.splitlines():
        if re.match(r"^\s*[0-9a-f]+:\s",line) and len(line.split("\t"))>2:
            ins=line.split("\t")[-1].strip()
            require(not re.search(r"\b(syscall|sysenter)\b|%[fg]s:",ins),
                    "foreign syscall or TLS instruction in guest: "+line)
    require("int    $0x80" in instr,"native trap missing")
    kernel=subprocess.check_output(["nm",str(args.build_dir/"guest-native-luau/guest_kernel.obj")],text=True)
    require("gu_personality_blob" not in kernel,"Linux personality linked")
    print("Native Luau artifact: zero unresolved imports, no dynamic loader, no TLS, no Linux syscall instruction or personality PASS",flush=True)
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in (512,4096)]:
            job.result()


if __name__=="__main__":
    main()
