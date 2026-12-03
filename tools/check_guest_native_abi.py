#!/usr/bin/env python3
"""Exercise the freestanding Eidolon executable, not the Luau ELF."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

from check_boot import firmware
from check_guest_packages import current, inbox
from check_guest_native_source import frame_totals, image_load_pages, require_image_release
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROMPT=b"native> "
READY=b"EIDOLON_NATIVE_ABI CPL3 entry, data reset, RW/NX memory and native recovery PASS"


def exercise(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid54-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        elf=(args.build_dir/"guest/native-user.elf").read_bytes()
        payloads={"/work/ready":b"seed ready", "/system/private":b"not guest readable",
                  "/work/bin/native.elf":elf, "/work/bin/truncated.elf":elf[:64]}
        payloads.update(inbox("1",{"main.luau":b"return 54"},name="health"))
        disk.write_bytes(build_image(192,payloads))
        label=f"m54-{sector}"+("-leased" if args.demand else "")
        with boot(args,code,variables,root/"exercise",disk,sector,label+"-live") as s:
            s.command("install-checked health 1",TOP,b"EIDOLON_PKG_HEALTH_UNAVAILABLE native ABI fixture")
            s.command("generation",TOP,b"generation 0001")
            snapshot=disk.read_bytes()
            entry=int.from_bytes(elf[24:32],"little")
            for path,reason in (
                ("/system/private", "path-outside-work"),
                ("native.elf", "path-outside-work"),
                ("/work/../system/private", "file-unavailable"),
                ("/work/bin", "file-unavailable"),
                ("/work/bin/absent.elf", "file-unavailable"),
                ("/work/bin/truncated.elf", "unsupported-layout"),
            ):
                s.command("elf check "+path,TOP,f"EIDOLON_ELF_REFUSED reason={reason}".encode())
            for _ in range(2):
                out=s.command("elf check /work/bin/native.elf",TOP,f"EIDOLON_ELF_LAYOUT entry={entry:016x}".encode())
                require(b"executed=no" in out and READY not in out, "inspection entered the ELF")
            require(disk.read_bytes()==snapshot, "ELF inspection changed the filesystem")
            baseline=frame_totals(s) if args.demand else None
            for command, expected in [("syscall-probe",b"fault=06"),
                                      ("fault-probe",b"fault=06"),
                                      ("timer-probe",b"REVOKED timer"),
                                      ("fail",b"REVOKED runtime-error")]:
                s.command("eid",PROMPT,READY)
                s.command("save failed",PROMPT,b"sealed; commit at the controller")
                s.command(command,TOP,expected)
                if args.demand:
                    require(frame_totals(s)==baseline,f"{command}: worker backing survived revocation")
                s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            s.command("eid",PROMPT,READY)
            s.command("read /system/private",PROMPT,b"DENIED")
            s.command("read ready",PROMPT,b"seed ready\r\n")
            refused=s.command("read réeady",PROMPT,b"input rejected: unsupported byte 0xc3")
            require(b"line too long" not in refused and b"seed ready" not in refused,
                    "probe misreported or acted on rejected input")
            s.command("x"*260,PROMPT,b"line too long")
            s.command("budget-probe",PROMPT,b"map budget exhausted as expected")
            s.command("map-probe",PROMPT,b"map budget reset")
            s.command("save native persistence",PROMPT,b"sealed; commit at the controller")
            s.command("exit",TOP,b"DRAFT_READY")
            if args.demand:
                require(frame_totals(s)==baseline,"successful worker leaked backing")
                require_image_release(s.log,args.image_pages,5)
            s.command("generation",TOP,b"generation 0001")
            s.command("commit",TOP,b"EIDOLON_GUEST_PUBLISHED generation=0002")
        gen,index=current(disk)
        require(gen==2 and "/work/native-result" in index and "/pkg/health/1/manifest" not in index,
                "unexpected durable generation or package metadata")
        with boot(args,code,variables,root/"cold",disk,sector,label+"-cold") as s:
            s.command("elf check /work/bin/native.elf",TOP,b"executed=no")
            s.command("eid",PROMPT,READY)
            s.command("read native-result",PROMPT,b"native persistence\r\n")
            s.command("exit",TOP,b"no sealed draft")
        print(f"Q35 stored ELF inspection {sector}: scoped committed file, refusal, no launch or writes, cold repeat PASS",flush=True)
            if args.demand:
                require_image_release(s.log,args.image_pages,1)
        if args.demand:
            print(f"Q35 native fault unwind {sector}: CPL3 faults, APIC timeout and runtime error return all frames PASS",
                  flush=True)
        print(f"Q35 native ABI {sector}: CPL3, image reset, bounded RW/NX pages and per-input work, nonlocal recovery, no Linux syscall handling, "
              "fault/timeout revocation, checked install refusal, scoped writes and cold reopen PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--demand",action="store_true",help="verify the leased worker ABI image")
    args=p.parse_args()
    args.selector="guest-native-abi-demand" if args.demand else "guest-native-abi"
    elf=args.build_dir/"guest/native-user.elf"
    args.image_pages=image_load_pages(elf)
    headers=subprocess.check_output(["readelf","-lW",str(elf)],text=True)
    require(not any(word in headers for word in ("INTERP","DYNAMIC","TLS","RWE")),
            "unexpected loader dependency or executable writable segment")
    require(not subprocess.check_output(["nm","-u",str(elf)],text=True).strip(),
            "native ELF has unresolved symbols")
    kernel=subprocess.check_output(["nm",str(args.build_dir/args.selector/"guest_kernel.obj")],text=True)
    require("gu_personality_blob" not in kernel,"native kernel linked a Linux personality")
    print("Freestanding native ELF: no dynamic interpreter, TLS, unresolved imports or personality reference PASS",flush=True)
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for task in [pool.submit(exercise,args,code,variables,w) for w in (512,4096)]:
            task.result()


if __name__=="__main__":
    main()
