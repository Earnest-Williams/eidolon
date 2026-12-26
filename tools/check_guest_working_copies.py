#!/usr/bin/env python3
"""Exercise the native boot-local CoW working copy, with independent disk reads."""
import argparse
import os
from pathlib import Path
import re
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_directory_drafts import LUAU, SCOPE, audit
from check_guest_launch import ended
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


def launch(s):
    s.command("eid-working-copy " + SCOPE, LUAU, b"SOURCE CPL3")
    s.command("h=fs.granted()", LUAU)


def stage(s):
    launch(s)
    s.command('print(fs.dir_read(h,"old"))', LUAU, b"original\r\n")
    s.command('fs.dir_create(h,"new","created"); fs.dir_replace(h,"old","new bytes")', LUAU)
    s.command('fs.dir_rename(h,"nested/start","moved"); fs.dir_rename(h,"moved","nested/moved")', LUAU)
    s.command('assert(not pcall(fs.dir_read,h,"nested/start")); print(fs.dir_read(h,"nested/moved"))',
              LUAU, b"before\r\n")
    s.command('fs.dir_replace(h,"nested/moved","renamed bytes")', LUAU)
    s.command('print(fs.dir_read(h,"new"),fs.dir_read(h,"old",4,5),fs.dir_read(h,"nested/moved"))',
              LUAU, b"created\tbytes\trenamed bytes\r\n")
    s.command("fs.dir_seal(h)", LUAU)
    s.command(":quit", TOP, b"DRAFT_READY")


def exercise(base, code, variables, sector):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    cuts = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    with TemporaryDirectory(prefix="eid-m105-working-copy-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling",
                                          "/work/native.elf": (base.build_dir/"guest/native-user.elf").read_bytes()},
                                     ["/system"]))
        with boot(prod, code, variables, root/"prod", disk, sector, f"working-copy-{sector}") as s:
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            snapshot = disk.read_bytes()
            s.command("eid-working-copy /system", TOP, b"directory grant refused")
            launch(s)
            for expression in (
                'fs.dir_read,h,"../outside"',
                'fs.dir_create,h,"old","overwrite"',
                'fs.dir_create,h,"no-parent/file","bad"',
                'fs.dir_replace,h,"nested","bad"',
                'fs.dir_rename,h,"old","nested/start"',
                'fs.dir_rename,h,"old","../project-other/file"',
                'fs.dir_rename,h,"old","absent/child"',
                'fs.begin',
            ):
                s.command(f'assert(not pcall({expression})); print("refused")', LUAU, b"refused\r\n")
            s.command('fs.dir_replace(h,"old",""); print(#fs.dir_read(h,"old"),#fs.dir_read(h,"old",20))',
                      LUAU, b"0\t0\r\n")
            s.command('fs.dir_rename(h,"old","moved"); fs.dir_create(h,"old","new")', LUAU)
            s.command('print(#fs.dir_read(h,"moved"),fs.dir_read(h,"old"))', LUAU, b"0\tnew\r\n")
            s.command("fs.dir_seal(h); fs.close_cap(h)", LUAU)
            s.command(":quit", TOP, b"no sealed draft")
            stage(s)
            s.command("elf check /work/native.elf", TOP, b"executed=no")
            require(disk.read_bytes() == snapshot, "inspection with a sealed working copy wrote to the live disk")
            s.command("discard", TOP, b"draft discarded")
            s.command("elf check /work/native.elf", TOP, b"executed=no")
            require(disk.read_bytes() == snapshot, "discard changed disk bytes")
            launch(s)
            s.command('fs.dir_replace(h,"old","no"); fs.dir_seal(h)', LUAU)
            s.command('print(pcall(function() return string.rep("a",5*1024*1024) end))',
                      LUAU, b"cannot publish a draft")
            s.command(":quit", TOP, b"REVOKED runtime-error")
            s.command("commit 7", TOP, b"NOT_PUBLISHED")
            require(disk.read_bytes() == snapshot, "caught OOM published working copy bytes")
            stage(s)
            # End the VM with a sealed but unpublished working copy.
        require(disk.read_bytes() == snapshot, "working copy survived a cold reset")
        with boot(cuts, code, variables, root/"before", disk, sector, f"working-copy-before-{sector}") as s:
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            s.command("fs-commit-cut-before", TOP, b"armed before publication")
            stage(s)
            out = s.command("commit 7", TOP, b"QUERY_REQUIRED")
            require(b"broker stopped before directory publication" in out, "pre-publication cut did not fire")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            audit(root, disk, False, 2)
            # The prior cut resolves without leaking the working copy slot.
            s.command("fs-commit-cut-after", TOP, b"armed after commit")
            stage(s)
            s.command("elf check /work/native.elf", TOP, b"executed=no")
            out = s.command("commit 7", TOP, b"QUERY_REQUIRED")
            require(b"BROKER_REPLY_LOST" in out and b"EIDOLON_BROKER_SWITCH" in out,
                    "acknowledgement loss did not replace the broker")
            receipt = b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000007 generation=0003"
            s.command("receipt 7", TOP, receipt)
            audit(root, disk, True, 3)
        with boot(prod, code, variables, root/"cold", disk, sector, f"working-copy-cold-{sector}") as s:
            s.command("receipt 7", TOP, receipt)
            launch(s)
            s.command('print(fs.dir_read(h,"new"),fs.dir_read(h,"nested/moved"))',
                      LUAU, b"created\trenamed bytes\r\n")
            s.command(":quit", TOP, b"no sealed draft")
            audit(root, disk, True, 3)
            launch(s)
            s.command('fs.dir_replace(h,"old","published in production"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit 8", TOP, b"PUBLISHED generation=0004")
            s.command("receipt 8", TOP, b"generation=0004 state=committed")
            saved = disk.read_bytes()
            # An identical edit log over generation 4 is not generation 3's
            # request. Querying the original ID still returns its receipt.
            launch(s)
            s.command('fs.dir_replace(h,"old","published in production"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit 8", TOP, b"EIDOLON_NATIVE_FS_CONFLICT")
            s.command("discard", TOP, b"draft discarded")
            s.command("receipt 8", TOP, b"generation=0004 state=committed")
            require(disk.read_bytes() == saved, "different-base request changed the disk")
            launch(s)
            s.command('print(fs.dir_read(h,"old"))', LUAU, b"published in production\r\n")
            s.command(":quit", TOP, b"no sealed draft")
        with boot(cuts, code, variables, root/"stale", disk, sector, f"working-copy-stale-{sector}") as s:
            launch(s)
            s.command('fs.dir_create(h,"not-published","private"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("fs-dir-test-rebind", TOP, b"directory rebound")
            rebound = disk.read_bytes()
            out = s.command("commit 9", TOP, b"NOT_PUBLISHED")
            require(b"reason=stale-grant" in out, "stale binding did not fence the working copy")
            require(disk.read_bytes() == rebound, "stale working copy changed the live disk")
            s.command("receipt 9", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            launch(s)  # refusal released the slot
            s.command(":quit", TOP, b"no sealed draft")
        print(f"M105 working copy {sector}: private CoW edits, discard and reset, original receipt across broker loss PASS",
              flush=True)


def smp_coexistence(base, code, variables, sector):
    profile = argparse.Namespace(**vars(base), selector="guest-native-smp-probe", cpu="max", smp=2)
    with TemporaryDirectory(prefix="eid-smp-working-copy-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        program = (base.build_dir/"guest/launch-user.elf").read_bytes()
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original",
                                           SCOPE+"/nested/start": b"before",
                                           "/work/launch.elf": program}, ["/system"], stable_ids=True))
        with boot(profile, code, variables, root/"smp", disk, sector, f"smp-working-copy-{sector}") as s:
            snapshot = disk.read_bytes()
            pinned = "--grant file:" + SCOPE + "/old /work/launch.elf"
            out = s.command(f"start --ap 1 --time 60000 {pinned} spin", TOP)
            job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
            require(job is not None, f"background launch did not open its file grant: {out!r}")
            if b"original" not in out:
                s.wait(b"original")
            stage(s)
            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
            out = ended(s, f"run {pinned}", 1, "exit", (b"original", b" EOF"))
            require(b"new bytes" not in out, "launch saw an uncommitted working copy")
            require(disk.read_bytes() == snapshot, "launch with a sealed working copy wrote to disk")
            s.command("commit 1", TOP, b"PUBLISHED generation=0002")
            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
            ended(s, f"run {pinned}", 1, "exit", (b"new bytes", b" EOF"))
            s.command("end " + job.group(1).decode(), TOP, b"reason=ended-by-console")
            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
        print(f"SMP working copy {sector}: background pin, sealed working copy, foreground launch and publication coexist PASS",
              flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", default="q35")
    p.add_argument("--build-dir", required=True, type=Path)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--smp-only", action="store_true")
    args = p.parse_args()
    code, variables = firmware()
    for sector in (512,4096):
        if args.smp_only:
            smp_coexistence(args, code, variables, sector)
        else:
            exercise(args, code, variables, sector)
