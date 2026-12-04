#!/usr/bin/env python3
"""Boot the native broker and exercise the controller-to-Luau file grant."""
import argparse
import json
import os
import re
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROMPT = b"luau> "
REFUSED = b"EIDOLON_PUBLISH_REFUSED capability sessions publish from the controller"


def stage(s, path="/work/start", expression='fs.write_at_cap(h,1,"BC")'):
    s.command(f"eid-cap-rw {path}", PROMPT, b"SOURCE CPL3")
    s.command(f"h=fs.granted(); {expression}; fs.seal_cap(h); print('sealed')",
              PROMPT, b"sealed\r\n")
    # A capability session publishes only through `commit ID` at the console.
    out = s.command(":commit", PROMPT, REFUSED)
    require(out.endswith(b"not published\r\n" + PROMPT) and b"publish?" not in out,
            f"a capability session reached the publish prompt: {out!r}")
    s.command(":quit", TOP, b"DRAFT_READY")


def check_files(s, original, replacement=None):
    s.command("eid", PROMPT, b"SOURCE CPL3")
    if replacement is None:
        s.command('print(fs.read("start"))', PROMPT, original+b"\r\n")
    else:
        s.command('print(fs.read("moved"),fs.read("start"))', PROMPT,
                  original+b"\t"+replacement+b"\r\n")
    s.command(":quit", TOP, b"no sealed draft")


def check_write(s, testing):
    s.command("eid-cap-rw /work/start", PROMPT, b"SOURCE CPL3")
    s.command('h=fs.granted(); fs.write_cap(h,"unsealed"); print(fs.read_cap(h))',
              PROMPT, b"alpha\r\n")
    s.command(":quit", TOP, b"no sealed draft")
    s.command("commit 1", TOP, b"NOT_PUBLISHED")
    s.command("eid-cap-rw /work/start", PROMPT, b"SOURCE CPL3")
    s.command('h=fs.granted(); fs.write_cap(h,"cancelled"); fs.seal_cap(h); fs.close_cap(h)',
              PROMPT)
    s.command(":quit", TOP, b"no sealed draft")
    s.command("commit 1", TOP, b"NOT_PUBLISHED")

    if testing:
        s.command("fs-commit-cut-before", TOP, b"armed before publication")
        stage(s)
        out = s.command("commit 1", TOP, b"QUERY_REQUIRED")
        require(b"cut before superblock publication" in out, "pre-publication cut not observed")
        out = s.command("receipt 1", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
        require(b"state=failed" in out, "current-lineage absence did not report state=failed")
        s.command("generation", TOP, b"generation 0002")
        check_files(s, b"alpha")
        s.command("fs-commit-cut-after", TOP, b"armed after commit")

    stage(s)
    out = s.command("commit 1", TOP, b"QUERY_REQUIRED" if testing else b"PUBLISHED generation=0003")
    if testing:
        require(b"EIDOLON_BROKER_SWITCH" in out, "publication restart not observed")
    s.command("receipt 1", TOP, b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000001 generation=0003")
    s.command("eid-cap-rw /system/native-fs-receipts", TOP, b"file grant refused rc=0b")
    if testing:
        s.command("fs-cap-test-rebind", TOP, b"FIXTURE rebound")
        s.command("generation", TOP, b"generation 0004")
        stage(s, "/work/moved")
        s.command("commit 1", TOP, b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000001 generation=0003")
        for path, expr in (
            ("/work/start", 'fs.write_at_cap(h,1,"BC")'),
            ("/work/moved", 'fs.write_at_cap(h,1,"XX")'),
            ("/work/moved", 'fs.write_at_cap(h,0,"BC")'),
            ("/work/moved", 'fs.write_cap(h,"BC")'),
        ):
            stage(s, path, expr)
            s.command("commit 1", TOP, b"EIDOLON_NATIVE_FS_CONFLICT")
            s.command("discard", TOP, b"draft discarded")
        s.command("generation", TOP, b"generation 0004")
        check_files(s, b"aBCha", b"replacement")
    else:
        s.command("fs-cap-test-rebind", TOP, b"unknown command")
        s.command("generation", TOP, b"generation 0003")
        check_files(s, b"aBCha")
        stage(s, expression='fs.write_cap(h,"new")')
        s.command("commit 2", TOP, b"PUBLISHED generation=0004")
        check_files(s, b"new")


def exercise(args, code, variables, sector, testing):
    args = argparse.Namespace(**vars(args))
    args.selector = "guest-native-broker-fs-test" if testing else "guest-native-source"
    args.cpu = "max"
    with TemporaryDirectory(prefix="eid-file-cap-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {"/work/start": b"alpha", "/work/other": b"beta"}, ["/system"]))
        with boot(args, code, variables, root / "vm", disk, sector, f"file-cap-{sector}") as s:
            s.command("eid-cap /work/start", TOP, b"file grant refused rc=0a")
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command("eid-cap /work/missing", TOP, b"file grant refused rc=04")
            s.command("eid-cap /work", TOP, b"file grant refused rc=06")
            if testing:
                s.command("fs-cap-cut-after", TOP, b"armed after capability read")
            s.command("eid-cap /work/start", PROMPT, b"SOURCE CPL3")
            s.command('print(pcall(fs.read,"other"),pcall(fs.stat,"start"),pcall(fs.begin))',
                      PROMPT, b"false\tfalse\tfalse")
            s.command('assert(journal==nil); assert(not pcall(fs.write,"other","no")); print("restricted")',
                      PROMPT, b"restricted\r\n")
            s.command('h=fs.granted(); print(fs.stat_cap(h).kind,fs.stat_cap(h).size)',
                      PROMPT, b"file\t5\r\n")
            out = s.command('print(fs.read_cap(h,1,3),#fs.read_cap(h,5,1))', PROMPT, b"lph\t0\r\n")
            if testing:
                require(b"EIDOLON_BROKER_SWITCH" in out, "broker replacement was not observed")
            s.command('print(fs.read_cap(h))', PROMPT, b"alpha\r\n")
            s.command('assert(not pcall(fs.write_cap,h,"no")); assert(not pcall(fs.write_at_cap,h,0,"no")); print("read-only")',
                      PROMPT, b"read-only\r\n")
            s.command('bad=string.rep("Z",8); print(pcall(fs.stat_cap,bad),pcall(fs.read_cap,bad,0,2))',
                      PROMPT, b"false\tfalse")
            out = s.command('print((h:gsub(".",function(c)return string.format("%02x",string.byte(c))end)))', PROMPT)
            previous = re.search(rb"(?:^|\n)([0-9a-f]{16})\r?\n", out)
            require(previous is not None, "opaque handle not printed by fixture")
            s.command('fs.close_cap(h); print(pcall(fs.granted),pcall(fs.stat_cap,h))',
                      PROMPT, b"false\tfalse")
            s.command(":quit", TOP, b"no sealed draft")
            s.command("eid-cap /work/other", PROMPT, b"SOURCE CPL3")
            old = "".join("\\" + str(x).zfill(3) for x in bytes.fromhex(previous[1].decode()))
            s.command(f'assert(not pcall(fs.read_cap,"{old}")); print(fs.read_cap(fs.granted()))',
                      PROMPT, b"beta\r\n")
            s.command(":quit", TOP, b"no sealed draft")
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command('assert(not pcall(fs.granted)); print(fs.read("start"),fs.generation())',
                      PROMPT, b"alpha\t2\r\n")
            s.command(":quit", TOP, b"no sealed draft")
            out = s.command("receipt 1", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            require(b"state=failed" in out, "current-lineage absence did not report state=failed")
            check_write(s, testing)
        print(f"{sector}-byte sectors: explicit grant, read/stat/close, no ambient path access, "
              f"stale handle refusal and atomic controller writes"
              f"{'; before/after cuts, broker replacement and rename/rebind replay' if testing else ''} PASS",
              flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="q35")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    for sector, testing in ((512, True), (4096, False)):
        exercise(args, code, variables, sector, testing)
