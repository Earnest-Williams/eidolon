#!/usr/bin/env python3
"""Defensive guest ABI checks for the CPL3 compatibility sandbox."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import hashlib
from pathlib import Path
import subprocess
import tempfile

from check_boot import firmware
from check_guest_luau import PROMPT
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix="eid50-") as tmp:
        root = Path(tmp)
        state = root / "state.raw"
        state.write_bytes(build_image(160, {"/work/ready": b"ok\n"}, ["/work"]))
        with boot(args, code, variables, root/"probe", state, logical, f"m50-{logical}-probe") as s:
            s.command("eid", PROMPT, b"EIDOLON_PERSONALITY_PROBE CPL3 startup/return/abi/memory PASS")
            s.command(':quit', TOP, b"EIDOLON_RT_ENOSYS number=0x0000000012345678 count=0x00000001")
            s.command("eid", PROMPT, b"EIDOLON_PERSONALITY_PROBE CPL3 startup/return/abi/memory PASS")
            s.command('fs.begin(); fs.write("denied","data"); fs.seal()', PROMPT)
            s.command(":fault-probe", TOP, b"EIDOLON_GUEST_REVOKED fault=06")
            s.command("commit", TOP, b"EIDOLON_GUEST_NOT_PUBLISHED")
            s.command("generation", TOP, b"generation 0001")
            s.command("eid", PROMPT, b"EIDOLON_PERSONALITY_PROBE CPL3 startup/return/abi/memory PASS")
            s.command(":event-probe", TOP, b"EIDOLON_GUEST_REVOKED bad-call")
            s.command("eid", PROMPT, b"EIDOLON_PERSONALITY_PROBE CPL3 startup/return/abi/memory PASS")
            s.command('print("new sandbox",fs.read("ready"))', PROMPT, b"new sandbox\tok")
            s.command(":quit", TOP, b"EIDOLON_GUEST_EXIT no sealed draft")
        print(f"Q35 ring-3 personality {logical}: startup, syscall/result convention, denied pointers and executable mappings, "
              "ENOSYS, unexpected #UD and out-of-context reply, clean restart PASS", flush=True)


def legacy(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix="eid50-legacy-") as tmp:
        root = Path(tmp)
        state = root / "state.raw"
        state.write_bytes(build_image(160, {"/work/legacy.luau": b"local n: number=39\nn += 3\nprint(n)\n"}))
        with boot(args, code, variables, root/"legacy", state, logical, f"m50-{logical}-legacy") as s:
            s.command("eid", PROMPT, b"EIDOLON_LUAU_READY")
            s.command(":run legacy.luau", PROMPT, b"42\r\n")
            s.command('fs.begin(); fs.write("legacy-result", "from M40"); fs.seal()', PROMPT)
            s.command(":quit", TOP, b"EIDOLON_GUEST_DRAFT_READY")
            s.command("commit", TOP, b"EIDOLON_GUEST_PUBLISHED generation=0002")
        with boot(args, code, variables, root/"legacy-cold", state, logical, f"m50-{logical}-legacy-cold") as s:
            s.command("eid", PROMPT, b"EIDOLON_LUAU_READY")
            s.command('print(fs.read("legacy-result"))', PROMPT, b"from M40\r\n")
            s.command(":quit", TOP, b"EIDOLON_GUEST_EXIT no sealed draft")
        print(f"Q35 original M40 glibc ELF {logical}: unchanged binary, compile, seal, controller commit and cold read PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--legacy-elf", type=Path)
    args = p.parse_args()
    args.selector = "guest-luau"
    if args.legacy_elf:
        want = "d7cd5e69bd69933052cb7ed9ad5d840a2365c05dd2835c45a2105df4f400e306"
        require(hashlib.sha256(args.legacy_elf.read_bytes()).hexdigest() == want,
                "not the original M40 ELF used for this fixture")
        require(args.legacy_elf.read_bytes() in
                (args.build_dir / "guest-luau/BOOTX64.EFI").read_bytes(),
                "the verified M40 ELF is not embedded in this EFI")

    root = args.build_dir
    def symbols(path):
        return subprocess.check_output(["nm", str(path)], text=True)
    kernel = symbols(root / "guest-luau/guest_kernel.obj") + symbols(root / "guest-luau/runtime.obj")
    blob = symbols(root / "guest/personality-blob.obj")
    personality = symbols(root / "guest/personality-linux.o")
    require("gu_rt_syscall" not in kernel and "gu_rt_report" not in kernel and
            "gu_personality_blob" in kernel and "gu_entry" in personality
            and "gu_entry" not in blob and "gu_entry" not in kernel,
            "compatibility handler leaked into the privileged link")
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(legacy if args.legacy_elf else exercise, args, code, variables, w) for w in (512, 4096)]:
            job.result()


if __name__ == "__main__":
    main()
