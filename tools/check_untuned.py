#!/usr/bin/env python3
"""Boot the already-built M27 seed on two previously unused QEMU profiles."""
import argparse
import hashlib
import json
import os
from pathlib import Path
from selectors import DefaultSelector, EVENT_READ
import shutil
import subprocess
import tempfile
from time import monotonic
from check_removable import firmware, launch, native_screen, require

PINNED = {
    "EFI/BOOT/BOOTX64.EFI": "1fc4e2947310fd896a46027a110acee7de0495581e0faea80d10f81a756735cf",
    "EIDOLON.BIN": "6845a1d9d4472035c9b56887b0e17f394008b3cb3c3c305b95d83d921b92e520",
}


def hashes(path):
    return {p.relative_to(path).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in path.rglob("*") if p.is_file()}


def microvm(args, root):
    folder=root/"microvm"
    esp=folder/"esp"
    shutil.copytree(args.build_dir/"removable",esp)
    require(hashes(esp)==PINNED,"microvm: stage not identical to frozen seed")
    command=[args.qemu,"-machine","microvm,acpi=on,pit=off,pic=off,rtc=on,pcie=off,isa-serial=on",
             "-cpu","Nehalem-v1","-accel","tcg","-m","512","-smp","2",
             "-bios",str(args.microvm_firmware.resolve()),
             "-nodefaults","-display","none","-monitor","none","-nic","none","-serial","stdio",
             "-drive",f"if=none,id=boot,format=raw,readonly=on,file=fat:{esp}",
             "-device","virtio-blk-device,drive=boot,bootindex=1"]
    (args.evidence/"microvm-command.json").write_text(json.dumps(command,indent=2)+"\n")
    trace=bytearray()
    tests=((b"EIDOLON_SHELL ready",b"help\r"),(b"hardware facts;",b"check\r"),
           (b"check-count",b"native\r"),(b"reason=no-linear-gop",b"exit\r"))
    pos=0
    timeout=monotonic()+args.timeout
    with (args.evidence/"microvm-stderr.log").open("wb") as err, subprocess.Popen(
            command,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=err,bufsize=0) as proc:
        try:
            with DefaultSelector() as sel:
                sel.register(proc.stdout,EVENT_READ)
                while (left:=timeout-monotonic())>0 and sel.select(left):
                    data=os.read(proc.stdout.fileno(),4096)
                    if not data: break
                    trace.extend(data)
                    if b"EIDOLON_SHELL exit" in trace or len(trace)>180000: break
                    if pos==len(tests): continue
                    marker,send=tests[pos]
                    ready=trace.count(b"EIDOLON_CHECK_OK")==2 if marker==b"check-count" else marker in trace
                    if ready and trace.rstrip().endswith(b"eidolon>"):
                        proc.stdin.write(send)
                        pos+=1
        finally:
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=4)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    (args.evidence/"microvm-console.log").write_bytes(trace)
    require(hashes(esp)==PINNED,"microvm: boot files changed")
    require(pos==len(tests) and b"EIDOLON_SHELL exit" in trace,
            f"microvm: console test failed after {pos} commands\n{trace[-6500:]!r}")
    require(trace.count(("sha256="+PINNED["EIDOLON.BIN"]+
                         " sha-impl=scalar sha-reason=capability-unavailable").encode())==2,
            "microvm: frozen payload or scalar oracle mismatch")
    require(b"EIDOLON_CHECK_FAIL" not in trace and b"sha=0" in trace,"microvm: conflicting evidence")
    print("PASS: QEMU microvm/Nehalem/VirtIO MMIO, scalar SHA-256, interactive UEFI serial shell")
    print("      No graphics framebuffer; the native command declined and returned to the serial shell.")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--evidence",type=Path,required=True)
    p.add_argument("--microvm-firmware",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--timeout",type=float,default=35)
    args=p.parse_args()
    args.evidence.mkdir(parents=True,exist_ok=True)
    frozen=args.build_dir/"removable"
    require(hashes(frozen)==PINNED,"not the byte-identical verified M27 seed")
    fw,var=firmware()
    with tempfile.TemporaryDirectory(prefix="eidolon-untuned-") as d:
        root=Path(d)
        q=dict(args=args,firmware_code=fw,firmware_vars=var,root=root,machine="pc-q35-10.0",
               cpu="EPYC-Rome-v4,+sha-ni",bus="nvme")
        launch(**q,name="q35-10.0-epyc-nvme")
        native_screen(**q,shell=True)
        print("PASS: Q35 10.0/EPYC Rome/NVMe, SHA-NI and working post-firmware keyboard shell")
        microvm(args,root)
    require(hashes(frozen)==PINNED,"frozen seed changed")
    (args.evidence/"seed-sha256.txt").write_text("".join(f"{h}  {p}\n" for p,h in PINNED.items()))
    print("PASS: both used byte-identical files; no Eidolon rebuild or patches")


if __name__=="__main__":
    main()
