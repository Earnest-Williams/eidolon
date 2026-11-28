#!/usr/bin/env python3
"""Exercise the public M38 shell and (optionally) cold-mount its result in QEMU."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import select
import signal
import subprocess
import tempfile

from check_boot import firmware
from check_generations import launch
from check_trial import require
from inspect_efs import evaluate, export
from mkefs import build_image

SCRIPT = ('local answer: number = 40\nanswer += 2\nfs.begin()\n'
          'fs.write("result", tostring(answer))\nfs.seal()\nprint(answer)\n')


def host(eid, root, disk):
    initial = build_image(192, {"/system/keep": b"baseline", "/work/nested/f": b"d",
                                    "/work/caf.luau": b"return 92137"},
                          recycle_pins=True)
    disk.write_bytes(initial)
    base = [str(eid), "--image", str(disk)]

    def cmd(*args, success=True, marker=None, input=None):
        r = subprocess.run(base+list(args), capture_output=True, timeout=18, input=input)
        require((r.returncode == 0)==success, str(args)+": "+repr(r))
        if marker:
            require(marker in r.stdout+r.stderr, f"{marker!r} missing: {r.stdout[:100]!r} {r.stderr[:500]!r}")
        return r

    cmd("-e", 'local x: number = 40; x += 2; print(x, fs.generation())', marker=b"42\t1")
    cmd("-e", "assert(io == nil and os == nil and debug == nil and require == nil "
        "and loadstring == nil and fs.commit == nil)")
    cmd("-e", "fs.read('/system/keep')", success=False, marker=b"DENIED")
    cmd("--scope","/work/nested","-e","assert(fs.read('f') == 'd')")
    cmd("--scope","/work/nested","-e","fs.stat('/work')",success=False,marker=b"DENIED")
    cmd("runfs","/system/keep",success=False,marker=b"DENIED")
    cmd("-e", 'fs.begin(); fs.read("../system/keep")', success=False, marker=b"PATH")
    cmd("-e", 'fs.begin(); fs.write("escape\\0suffix", "x")', success=False, marker=b"PATH")
    cmd("runfs", "caf.luau", marker=b"92137")
    bad_path = b"PATH (invalid path; printable ASCII only)"
    for rejected in (cmd("runfs", "café.luau", success=False, marker=bad_path),
                     cmd("repl", input='fs.read("café.luau")\n:quit\n'.encode(),
                         success=False, marker=bad_path)):
        require(b"MISSING" not in rejected.stderr and b"92137" not in rejected.stdout,
                "host treated unsupported name as missing or ran its ASCII neighbour")
    cmd("-e", 'fs.begin(); fs.write("scratch","discard"); assert(fs.read("scratch",1,3) == "isc"); fs.seal()')
    cmd("--commit","-e",'fs.begin(); fs.write("failed","unsealed")',success=False, marker=b"seal")
    cmd("--commit","-e",'fs.begin(); fs.write("failed","bad"); fs.seal(); error("deliberate")',
        success=False, marker=b"deliberate")
    cmd("--commit","-e",'fs.begin(); fs.write("failed","bad"); fs.seal(); fs.write("second","bad")',
        success=False, marker=b"STATE")
    cmd("--commit","-e",'fs.begin(); fs.write("failed","bad"); fs.discard(); assert(fs.generation()=="1")')
    cmd("--commit","-e",'fs.begin(); fs.write("failed","bad"); fs.seal(); while true do end',
        success=False, marker=b"deadline")
    cmd("--commit","-e",
        'fs.begin(); fs.write("failed","bad"); fs.seal(); print(string.rep("x", 100000))',
        success=False)
    cmd("--commit","-e",
        'fs.begin(); fs.write("failed","bad"); fs.seal(); print(string.rep("x", 40*1024*1024))',
        success=False, marker=b"memory")
    cmd("--commit","repl",input=b'fs.begin()\nfs.write("failed","bad")\nunknown()\nfs.seal()\n:quit\n',
        success=False, marker=b"nil")
    with subprocess.Popen(base+["--commit","-e",
                                'fs.begin(); fs.write("failed","bad"); fs.seal(); print("staged"); while true do end'],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,start_new_session=True) as task:
        ready,_,_ = select.select([task.stdout],[],[],5)
        require(ready and task.stdout.readline()==b"staged\n", "worker did not seal before test kill")
        os.killpg(task.pid,signal.SIGKILL)
        out,err=task.communicate(timeout=5)
        require(task.returncode==-signal.SIGKILL, f"forced termination: {out} {err}")
    require(disk.read_bytes()==initial,"preview, error, policy failure, or killed worker wrote the image")
    print("Luau CLI: typed source, scoped reads, protected APIs, draft-only default, limits and no-write failure paths PASS",flush=True)

    fixed_path=root/"install.luau"
    fixed_path.write_text(f'fs.begin()\nfs.write("answer.luau", {json.dumps(SCRIPT)})\nfs.seal()\n')
    cmd("--commit","run",str(fixed_path),marker=b"published generation 2")
    cmd("runfs","answer.luau",marker=b"42")  # Same script in preview, writes no bytes.
    cmd("-e",'assert(fs.generation() == "2"); fs.read("result")',success=False,marker=b"MISSING")
    cmd("--commit","runfs","answer.luau",marker=b"published generation 3")
    r=cmd("repl",input=b'x = 40\nx += 2\nx\nfs.stat("result")\nfs.read("result")\n:quit\n')
    require(r.stdout.splitlines()[0]==b"42" and r.stdout.splitlines()[-1]==b"42" and
            b"size=2" in r.stdout and b"kind=file" in r.stdout,"REPL state, structured stat, or fresh persisted read")
    with disk.open("rb") as f:
        report=evaluate(f)
        require(report["selected"]==3 and not report["pin_quarantine"], "independent generation")
        bank=next(b for b in report["banks"] if b.get("valid") and b["generation"]==3)
        for path,want in (("answer.luau",SCRIPT.encode()),("result",b"42")):
            result=root/f"export-{path}"
            export(f,bank["files"]["/work/"+path],result)
            require(result.read_bytes()==want,f"on-disk bytes differ: {path}")
        require("/work/failed" not in bank["files"],"failed transaction visible")
    print("Luau CLI: persisted and ran stored typed source; fresh REPL and independent inspector verified generation 3 PASS",flush=True)

    binary=root/"not-source.luau"
    binary.write_bytes(b"\x06\x00not text")
    cmd("run",str(binary),success=False,marker=b"NUL-free")
    too_large=root/"large.luau"
    too_large.write_bytes(b" "*65537)
    cmd("run",str(too_large),success=False,marker=b"64 KiB")
    cmd("runfs","nested",success=False,marker=b"KIND")


def qemu(args, root, disk):
    before=disk.read_bytes()
    code, variables=firmware()
    def check(logical):
        nsid=1 if logical==512 else 7
        device=root/f"nvme-{logical}.raw"
        device.write_bytes(before)
        name=f"cold-{logical}"
        log=launch(args,code,variables,root/name,device,"Haswell",name,
                   selector="efs-shell-read",prefix="m38",
                   terminal=re.compile(rb"EIDOLON_SHELL_COLD_(?:OK|FAIL)"),
                   transport="nvme",nsid=nsid,logical=logical)
        require(b"EIDOLON_KERNEL_OK post-exit-boot-services" in log and
                f"EIDOLON_FS_NVME ns={nsid:08x} sector={logical:04x}".encode() in log and
                b"EIDOLON_SHELL_COLD_OK gen=0003" in log,
                f"native read failed: {log[-1500:]!r}")
        require(device.read_bytes()==before,"native verification changed the volume")
        print(f"QEMU: native NVMe cold mount ({logical}-byte sectors), exact script and result, zero writes PASS",flush=True)
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(check,[512,4096]))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--eid",type=Path,required=True)
    p.add_argument("--qemu-machine",dest="machine")
    p.add_argument("--build-dir",type=Path)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--timeout",type=float,default=45)
    args=p.parse_args()
    with tempfile.TemporaryDirectory(prefix="eidolon-m38-") as tmp:
        root=Path(tmp)
        disk=root/"shell.raw"
        host(args.eid.resolve(),root,disk)
        if args.machine:
            qemu(args,root,disk)


if __name__=="__main__":
    main()
