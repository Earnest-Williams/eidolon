#!/usr/bin/env python3
"""M104: cap-relative multi-file drafts and receipt recovery after broker death."""
import argparse
import os
import struct
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from inspect_efs import export
from check_guest_packages import current
from mkefs import BLOCK, MAX_ENTRIES as ENTRIES, build_image, minimum_blocks, spare_blocks

LUAU = b"luau> "
SCOPE = "/work/project"
REFUSED = b"EIDOLON_PUBLISH_REFUSED capability sessions publish from the controller"
LEDGER = "/system/native-fs-receipts"


def launch(s, scope=SCOPE):
    s.command("eid-cap-dir " + scope, LUAU, b"SOURCE CPL3")
    s.command("h=fs.granted()", LUAU)


def stage(s, destination="nested/moved", scope=SCOPE):
    launch(s, scope)
    s.command('fs.dir_create(h,"new","created"); fs.dir_replace(h,"old","new bytes")', LUAU)
    s.command(f'fs.dir_rename(h,"nested/start","{destination}")', LUAU)
    s.command(f'fs.dir_replace(h,"{destination}","renamed bytes")', LUAU)
    s.command("fs.dir_seal(h)", LUAU)
    # A directory session publishes only through `commit ID` at the console.
    out = s.command(":commit", LUAU, REFUSED)
    require(out.endswith(b"not published\r\n" + LUAU) and b"publish?" not in out,
            f"a directory session reached the publish prompt: {out!r}")
    s.command(":quit", TOP, b"DRAFT_READY")


def audit(root, disk, committed, generation):
    gen, files = current(disk)
    require(gen == generation, f"expected generation {generation}; disk has {gen}")
    expected = {"/work/outside": b"untouched", "/work/project-other/file": b"sibling"}
    expected.update({
        SCOPE+"/old": b"new bytes" if committed else b"original",
        SCOPE+("/nested/moved" if committed else "/nested/start"):
            b"renamed bytes" if committed else b"before",
    })
    if committed:
        expected[SCOPE+"/new"] = b"created"
    absent = [SCOPE+"/escaped", "/work/escaped", "/system/escaped", SCOPE+"/nested/other"]
    absent += [SCOPE+"/nested/start"] if committed else [SCOPE+"/new", SCOPE+"/nested/moved", LEDGER]
    require(not any(name in files for name in absent), "unexpected path or partial draft on disk")
    with disk.open("rb") as f:
        dest = root/"export.bin"
        for name, value in expected.items():
            require(name in files, f"missing {name}")
            dest.unlink(missing_ok=True)
            export(f, files[name], dest)
            require(dest.read_bytes() == value, f"wrong bytes for {name}")
        if committed:
            dest.unlink(missing_ok=True)
            export(f, files[LEDGER], dest)
            b = dest.read_bytes()
            require(b[:8] == b"EIDNFS3\x00" and len(b) == 80, "expected exactly one receipt")
            require(struct.unpack_from("<QQ", b, 8) == (7, generation), "wrong receipt ID or generation")


def exercise(base, code, variables, sector):
    args = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    with TemporaryDirectory(prefix="eid-m104-dir-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling"},
                                     ["/system"]))
        with boot(args, code, variables, root/"first", disk, sector, f"dir-{sector}") as s:
            s.command("eid-cap-dir " + SCOPE, TOP, b"directory grant refused rc=0a")
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command("eid-cap-dir /system", TOP, b"directory grant refused rc=0b")
            s.command("eid-cap-dir " + SCOPE+"/old", TOP, b"directory grant refused rc=06")
            launch(s)
            s.command(":help", LUAU, b"dir_create, dir_replace, dir_rename, dir_seal")
            s.command('print(fs.dir_read(h,"old"))', LUAU, b"original\r\n")
            s.command('print(pcall(fs.read,"outside"),pcall(fs.begin),journal==nil)',
                      LUAU, b"false\tfalse\ttrue")
            for name in ('/work/outside', '../outside', '../project-other/file',
                         'nested/../old', 'nested//start', './old', 'nested/', 'old\\000junk'):
                s.command(f'assert(not pcall(fs.dir_read,h,"{name}")); print("denied")', LUAU, b"denied\r\n")
            s.command('assert(not pcall(fs.dir_create,h,"../escaped","bad")); print("denied")',
                      LUAU, b"denied\r\n")
            s.command('assert(not pcall(fs.dir_replace,h,"/work/outside","bad")); print("denied")',
                      LUAU, b"denied\r\n")
            s.command('assert(not pcall(fs.dir_rename,h,"old","../../system/escaped")); print("denied")',
                      LUAU, b"denied\r\n")
            s.command('assert(not pcall(fs.dir_rename,h,"../outside","escaped")); print("denied")',
                      LUAU, b"denied\r\n")
            s.command('assert(not pcall(fs.dir_read,string.rep("x",8),"old")); print("denied")',
                      LUAU, b"denied\r\n")
            s.command('fs.dir_create(h,"new","never published")', LUAU)
            s.command(":quit", TOP, b"no sealed draft")
            s.command("commit 7", TOP, b"NOT_PUBLISHED")
            # Closing the grant revokes the already sealed resident log, too.
            launch(s)
            s.command('fs.dir_create(h,"new","closed"); fs.dir_seal(h); fs.close_cap(h)', LUAU)
            s.command(":quit", TOP, b"no sealed draft")
            s.command("commit 7", TOP, b"NOT_PUBLISHED")
            launch(s)
            s.command('for i=1,8 do fs.dir_create(h,"capacity"..i,"") end', LUAU)
            s.command('assert(not pcall(fs.dir_create,h,"ninth","")); print("bounded")', LUAU, b"bounded\r\n")
            s.command(":quit", TOP, b"no sealed draft")
            # A caught OOM must not clear publication disqualification
            # when the REPL continues, including across :reset.
            launch(s)
            s.command('fs.dir_create(h,"new","no"); fs.dir_replace(h,"old","no"); fs.dir_seal(h)', LUAU)
            out = s.command('local ok,e=pcall(function() return string.rep("a",5*1024*1024) end); print(ok,e)',
                            LUAU, b"cannot publish a draft")
            require(b"false" in out and b"memory" in out, "the caught allocation failure did not run")
            s.command(":reset", LUAU)
            s.command('print(fs.dir_read(fs.granted(),"old"))', LUAU, b"original\r\n")
            s.command(":quit", TOP, b"REVOKED runtime-error")
            s.command("commit 7", TOP, b"NOT_PUBLISHED")
            audit(root,disk,False,2)
            # Apply an earlier operation in RAM and then fail a later
            # operation. The controller must not publish the prefix.
            launch(s)
            s.command('fs.dir_create(h,"new","no"); fs.dir_rename(h,"absent","moved"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            out = s.command("commit 7", TOP, b"NOT_PUBLISHED")
            require(b"edit=02 operation=rename reason=source-or-parent-missing rc=04" in out,
                    "refusal did not name the failing edit")
            audit(root,disk,False,2)
            s.command("fs-commit-cut-before", TOP, b"armed before publication")
            stage(s)
            out = s.command("commit 7", TOP, b"QUERY_REQUIRED")
            require(b"broker stopped before directory publication" in out, "pre-publication broker stop missing")
            out = s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            require(b"state=failed" in out and b"EIDOLON_BROKER_SWITCH" in out, "absence and broker restart not proved")
            audit(root,disk,False,2)
        with boot(args, code, variables, root/"second", disk, sector, f"dir-retry-{sector}") as s:
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            s.command("fs-commit-cut-after", TOP, b"armed after commit")
            stage(s)
            out = s.command("commit 7", TOP, b"QUERY_REQUIRED")
            require(b"BROKER_REPLY_LOST" in out and b"EIDOLON_BROKER_STOP vector=" in out
                    and b"EIDOLON_BROKER_SWITCH" in out, "post-publication broker death/replacement missing")
            receipt = b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000007 generation=0003"
            s.command("receipt 7", TOP, receipt)
            audit(root,disk,True,3)
            snapshot = disk.read_bytes()
            stage(s)
            s.command("commit 7", TOP, receipt)
            require(disk.read_bytes() == snapshot, "exact replay issued disk writes")
            audit(root,disk,True,3)
            stage(s,"nested/other")
            s.command("commit 7", TOP, b"EIDOLON_NATIVE_FS_CONFLICT")
            s.command("discard", TOP, b"draft discarded")
            stage(s, scope="/work/project-other")
            s.command("commit 7", TOP, b"EIDOLON_NATIVE_FS_CONFLICT")
            s.command("discard", TOP, b"draft discarded")
            require(disk.read_bytes() == snapshot, "conflicting retry issued disk writes")
            audit(root,disk,True,3)
        prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
        prod_disk = root/"production.raw"
        prod_disk.write_bytes(disk.read_bytes())
        with boot(prod, code, variables, root/"cold", prod_disk, sector, f"dir-cold-{sector}") as s:
            s.command("receipt 7", TOP, receipt)
            s.command("fs-dir-test-rebind", TOP, b"unknown command")
            launch(s)
            s.command('print(fs.dir_read(h,"new"),fs.dir_read(h,"nested/moved"))',
                      LUAU, b"created\trenamed bytes\r\n")
            s.command(":quit", TOP, b"no sealed draft")
            audit(root,prod_disk,True,3)
            launch(s)
            s.command('fs.dir_create(h,"production","ok"); fs.dir_replace(h,"old","live")', LUAU)
            s.command('fs.dir_rename(h,"production","nested/production"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit 8", TOP, b"PUBLISHED generation=0004")
            s.command("receipt 8", TOP, b"generation=0004 state=committed")
            launch(s)
            s.command('print(fs.dir_read(h,"nested/production"),fs.dir_read(h,"old"))', LUAU, b"ok\tlive\r\n")
            s.command(":quit", TOP, b"no sealed draft")
        with boot(args, code, variables, root/"rebind", disk, sector, f"dir-rebind-{sector}") as s:
            launch(s)
            s.command('fs.dir_create(h,"escaped","no"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("fs-dir-test-rebind", TOP, b"directory rebound")
            out = s.command("commit 8", TOP, b"NOT_PUBLISHED")
            require(b"reason=stale-grant" in out, "replacement did not report a stale grant")
            s.command("receipt 8", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            gen, files = current(disk)
            require(gen == 4 and SCOPE+"/escaped" not in files and "/work/retired/escaped" not in files,
                    "stale grant retargeted to either the old directory or replacement")
        print(f"M104 directory drafts {sector}: scoped create/rename/replace, both broker cuts, "
              "cold receipt and exact replay, no partial or out-of-scope writes PASS", flush=True)


def capacity(base, code, variables, sector, entries=False):
    args = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    with TemporaryDirectory(prefix="eid-m104-space-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        # Two data blocks free beyond the metadata reserve. The large batch
        # needs two data blocks plus one for the ledger; the small batch fits.
        contents = {SCOPE+"/old": b"original"}
        if entries:
            # One name short of the limit, directories included. The larger
            # batch occupies the last slot before its receipt can be staged.
            names = len({SCOPE, SCOPE+"/old", "/system", "/work"})
            contents.update({f"/work/f{i:05}": b"" for i in range(ENTRIES-1-names)})
            sizes = {name: len(data) for name, data in contents.items()}
            blocks = minimum_blocks(sizes, ["/system"]) + 64
        else:
            sizes = {SCOPE+"/old": 8, "/work/ballast": BLOCK}
            contents["/work/ballast"] = b"x"*((1 + spare_blocks(64, sizes, ["/system"]) - 2)*BLOCK)
            blocks = 64
        disk.write_bytes(build_image(blocks, contents, ["/system"], stable_ids=True))
        with boot(args, code, variables, root/"vm", disk, sector, f"dir-space-{sector}") as s:
            snapshot = disk.read_bytes()
            launch(s)
            s.command('fs.dir_create(h,"new","created"); fs.dir_replace(h,"old","changed"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            out = s.command("commit 5", TOP, b"NOT_PUBLISHED")
            reason = b"reason=receipt-unavailable" if entries else b"reason=no-data-space"
            require(reason in out, "expected batch and receipt together to exceed capacity")
            require(disk.read_bytes() == snapshot, "capacity refusal changed the disk")
            s.command("receipt 5", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            launch(s)
            s.command('fs.dir_replace(h,"old","changed"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit 5", TOP, b"PUBLISHED generation=0002")
            s.command("receipt 5", TOP, b"generation=0002 state=committed")
        gen, files = current(disk)
        require(gen==2 and SCOPE+"/new" not in files and LEDGER in files, "wrong capacity boundary")
        with disk.open("rb") as f:
            exported=root/"old"
            export(f, files[SCOPE+"/old"], exported)
            require(exported.read_bytes()==b"changed", "smaller batch did not publish")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", default="q35")
    p.add_argument("--build-dir", required=True, type=Path)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    capacity(args, code, variables, 4096, entries=True)
    for sector in (512,4096):
        capacity(args, code, variables, sector)
        exercise(args, code, variables, sector)
