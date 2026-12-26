#!/usr/bin/env python3
"""Cold reboot and broker-cut checks for one saved, unpublished working copy."""
import argparse
import os
import signal
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_directory_drafts import LUAU, SCOPE, audit
from check_guest_worker import TOP, boot
from check_guest_working_copies import launch, stage
from check_guest_packages import current
from check_trial import require
from inspect_efs import export
from mkefs import BLOCK, build_image, spare_blocks

CHECKPOINT = "/system/native-working-copy"


def check_state(root, disk, committed, generation, saved):
    audit(root, disk, committed, generation)
    _, files = current(disk)
    require((CHECKPOINT in files) == saved, "wrong durable checkpoint state")


def exercise(base, code, variables, sector):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    cuts = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    with TemporaryDirectory(prefix="eid-working-copy-checkpoint-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling"},
                                     ["/system"]))
        with boot(prod, code, variables, root/"save", disk, sector, f"working-copy-save-{sector}") as s:
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command("working-copy status", TOP, b"no-saved-working-copy")
            stage(s)
            original_root = disk.read_bytes()
            s.command("working-copy status", TOP, b"no-saved-working-copy")
            require(disk.read_bytes() == original_root, "status changed the disk without a checkpoint")
            s.command("working-copy save 7", TOP, b"EIDOLON_WORKING_COPY_SAVED")
            s.command("working-copy status", TOP, b"EIDOLON_WORKING_COPY_PENDING")
            check_state(root, disk, False, 3, True)
            committed_root = disk.read_bytes()
            # A second RAM working copy cannot overwrite or compete with the checkpoint.
            launch(s)
            s.command('fs.dir_replace(h,"old","wrong"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            out = s.command("working-copy status", TOP, b"id=0000000000000007 generation=0003")
            require(b"EIDOLON_WORKING_COPY_PENDING" in out, "status did not report the saved draft as pending")
            require(disk.read_bytes() == committed_root, "status changed the saved checkpoint")
            s.command("working-copy publish 7", TOP, b"other-draft-pending")
            s.command("working-copy drop", TOP, b"other-draft-pending")
            s.command("working-copy save 8", TOP, b"checkpoint-exists")
            s.command("commit 7", TOP, b"saved working copy pending")
            s.command("discard", TOP, b"draft discarded")
            require(disk.read_bytes() == committed_root, "conflicting draft changed saved state")
        stale = root/"stale.raw"
        stale.write_bytes(disk.read_bytes())
        corrupted = root/"corrupt.raw"
        _, files = current(disk)
        bad = bytearray(disk.read_bytes())
        at = files[CHECKPOINT]["extents"][0][2]*BLOCK + 200
        bad[at] ^= 1  # accidental checkpoint payload damage, intact filesystem metadata
        corrupted.write_bytes(bad)
        with boot(prod, code, variables, root/"corrupt", corrupted, sector, f"working-copy-corrupt-{sector}") as s:
            s.command("working-copy status", TOP, b"checkpoint-unreadable")
            s.command("working-copy publish 7", TOP, b"checkpoint-unreadable")
            require(corrupted.read_bytes() == bad, "damaged checkpoint allowed a write")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            s.command("working-copy drop", TOP, b"EIDOLON_WORKING_COPY_DROPPED")
            check_state(root, corrupted, False, 4, False)
        with boot(cuts, code, variables, root/"before", disk, sector, f"working-copy-pre-cut-{sector}") as s:
            s.command("working-copy status", TOP, b"id=0000000000000007 generation=0003")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            s.command("working-copy publish 8", TOP, b"different-operation")
            check_state(root, disk, False, 3, True)
            s.command("fs-commit-cut-before", TOP, b"armed before publication")
            out = s.command("working-copy publish 7", TOP, b"QUERY_REQUIRED")
            require(b"broker stopped before directory publication" in out, "pre-publication cut did not fire")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            check_state(root, disk, False, 3, True)
        with boot(cuts, code, variables, root/"after", disk, sector, f"working-copy-post-cut-{sector}") as s:
            s.command("working-copy status", TOP, b"EIDOLON_WORKING_COPY_PENDING")
            s.command("fs-commit-cut-after", TOP, b"armed after commit")
            out = s.command("working-copy publish 7", TOP, b"QUERY_REQUIRED")
            require(b"BROKER_REPLY_LOST" in out and b"EIDOLON_BROKER_SWITCH" in out, "post-cut missing")
            s.command("receipt 7", TOP, b"generation=0004 state=committed")
            check_state(root, disk, True, 4, False)
        with boot(prod, code, variables, root/"cold", disk, sector, f"working-copy-post-cold-{sector}") as s:
            snap = disk.read_bytes()
            s.command("working-copy publish 7", TOP, b"no-saved-working-copy")
            s.command("receipt 7", TOP, b"generation=0004 state=committed")
            require(disk.read_bytes() == snap, "receipt lookup or absent checkpoint wrote to disk")
            check_state(root, disk, True, 4, False)
            launch(s)
            s.command('fs.dir_replace(h,"old",string.rep("x",4096)); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("working-copy save 8", TOP, b"generation=0005")
            s.command("working-copy publish 8", TOP, b"PUBLISHED generation=0006")
            s.command("working-copy status", TOP, b"no-saved-working-copy")
            launch(s)
            s.command('print(#fs.dir_read(h,"old"))', LUAU, b"4096\r\n")
            s.command(":quit", TOP, b"no sealed draft")
        with boot(cuts, code, variables, root/"stale", stale, sector, f"working-copy-stale-{sector}") as s:
            launch(s)
            s.command('fs.dir_replace(h,"old","rebind"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("fs-dir-test-rebind", TOP, b"directory rebound")
            s.command("discard", TOP, b"draft discarded")
            snap = stale.read_bytes()
            s.command("working-copy status", TOP, b"EIDOLON_WORKING_COPY_STALE")
            s.command("working-copy publish 7", TOP, b"stale-base")
            require(stale.read_bytes() == snap, "stale checkpoint wrote to disk")
            s.command("working-copy drop", TOP, b"EIDOLON_WORKING_COPY_DROPPED")
            s.command("working-copy status", TOP, b"no-saved-working-copy")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            gen, files = current(stale)
            require(gen == 5 and CHECKPOINT not in files and SCOPE+"/new" not in files
                    and "/work/retired/new" not in files, "dropping checkpoint applied staged edits")
        print(f"M105 saved working copy {sector}: cold checkpoint, atomic consume and receipt, stale refusal PASS",
              flush=True)


def interrupted(s, operation, fence, parked):
    selected = "selection" if fence == "select" else "prepare"
    mode = "park" if parked else "lost"
    s.command(f"fs-working-copy-{mode}-{fence}", TOP, b"armed save/drop fence")
    if parked:
        marker = f"parked after {selected} fence\r\n".encode()
        s.command(operation, marker)
        s.vm.kill()
        require(s.vm.wait(timeout=5) == -signal.SIGKILL, "QEMU did not exit via SIGKILL")
    else:
        status = "SAVE" if operation.startswith("working-copy save") else "DROP"
        out = s.command(operation, TOP, f"EIDOLON_WORKING_COPY_{status}_UNKNOWN".encode())
        require(f"lost {selected} fence acknowledgement".encode() in out, "wrong or missing fence fault")


def uncertain_save_drop(base, code, variables, sector, parked=False):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    cuts = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    mode = "kill" if parked else "lost"
    with TemporaryDirectory(prefix=f"eid-working-copy-{mode}-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling"},
                                     ["/system"]))
        with boot(prod, code, variables, root/"base", disk, sector, f"working-copy-{mode}-base-{sector}") as s:
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command(f"fs-working-copy-{'park' if parked else 'lost'}-select", TOP, b"unknown command")
            check_state(root, disk, False, 2, False)
        initial = disk.read_bytes()
        selected_checkpoint = root/"saved.raw"
        for fence in ("prepare", "select"):
            saved = fence == "select"
            image = root/f"save-{fence}.raw"
            image.write_bytes(initial)
            generation = 2+saved
            marker = b"EIDOLON_WORKING_COPY_PENDING" if saved else b"no-saved-working-copy"
            with boot(cuts, code, variables, root/f"save-{fence}", image, sector,
                      f"working-copy-{mode}-save-{fence}-{sector}") as s:
                stage(s)
                interrupted(s, "working-copy save 7", fence, parked)
                check_state(root, image, False, generation, saved)
                if not parked:
                    # Prove disk lookup is not blocked by a retained RAM twin, and
                    # a plain commit cannot publish the former in-memory batch.
                    s.command("working-copy status", TOP, marker)
                    s.command("commit 7", TOP, b"NOT_PUBLISHED")
                    s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
                    launch(s)
                    s.command(":quit", TOP, b"no sealed draft")
            with boot(prod, code, variables, root/f"cold-save-{fence}", image, sector,
                      f"working-copy-{mode}-cold-save-{fence}-{sector}") as s:
                s.command("working-copy status", TOP, marker)
                s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
                check_state(root, image, False, generation, saved)
            if saved:
                selected_checkpoint.write_bytes(image.read_bytes())
        _, files = current(selected_checkpoint)
        original = root/"original-record"
        with selected_checkpoint.open("rb") as f:
            export(f, files[CHECKPOINT], original)
        for fence in ("prepare", "select"):
            kept = fence == "prepare"
            image = root/f"drop-{fence}.raw"
            image.write_bytes(selected_checkpoint.read_bytes())
            generation = 3+int(not kept)
            marker = b"EIDOLON_WORKING_COPY_PENDING" if kept else b"no-saved-working-copy"
            with boot(cuts, code, variables, root/f"drop-{fence}", image, sector,
                      f"working-copy-{mode}-drop-{fence}-{sector}") as s:
                s.command("working-copy status", TOP, b"EIDOLON_WORKING_COPY_PENDING")
                interrupted(s, "working-copy drop", fence, parked)
                check_state(root, image, False, generation, kept)
                if not parked:
                    s.command("working-copy status", TOP, marker)
            with boot(prod, code, variables, root/f"cold-drop-{fence}", image, sector,
                      f"working-copy-{mode}-cold-drop-{fence}-{sector}") as s:
                s.command("working-copy status", TOP, marker)
                s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
                check_state(root, image, False, generation, kept)
                if kept:
                    _, files = current(image)
                    retained = root/"retained-record"
                    with image.open("rb") as f:
                        export(f, files[CHECKPOINT], retained)
                    require(retained.read_bytes() == original.read_bytes(), "interrupted drop altered saved bytes")
                    # Validate every staged edit from the unknown-save record,
                    # not merely the existence or checksum of the file.
                    s.command("working-copy publish 7", TOP, b"PUBLISHED generation=0004")
                    check_state(root, image, True, 4, False)
        detail = "SIGKILL and cold root" if parked else "lost acknowledgement, cold root and no RAM twin"
        print(f"M105 saved working copy fences {sector}: save/drop {detail} PASS", flush=True)


def refusal_preserves_state(base, code, variables, sector):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    with TemporaryDirectory(prefix="eid-working-copy-refusals-") as tmp:
        root = Path(tmp)
        wrong_kind = root/"wrong-kind.raw"
        wrong_kind.write_bytes(build_image(64, {SCOPE+"/old": b"original"}, [CHECKPOINT]))
        with boot(prod, code, variables, root/"wrong-kind", wrong_kind, sector,
                  f"working-copy-drop-wrong-kind-{sector}") as s:
            snapshot = wrong_kind.read_bytes()
            s.command("working-copy status", TOP, b"checkpoint-unreadable")
            s.command("working-copy drop", TOP, b"checkpoint-not-file")
            require(wrong_kind.read_bytes() == snapshot, "drop deleted a directory")

        for free in (2, 3):
            disk = root/f"free-{free}.raw"
            # The ballast leaves exactly `free` data blocks beyond the
            # metadata reserve. The two 4 KiB replacements plus checkpoint
            # metadata require three blocks to save; publishing needs three
            # fresh blocks on its own. Use a smaller batch for the
            # publish-only refusal so that saving succeeds and consumes one
            # of its three free blocks.
            payload = 'string.rep("x",4096)' if free == 2 else '"updated"'
            files = {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before"}
            sizes = {name: len(data) for name, data in files.items()} | {"/work/ballast": BLOCK}
            files["/work/ballast"] = b"x"*((1 + spare_blocks(64, sizes, ["/system"]) - free)*BLOCK)
            disk.write_bytes(build_image(64, files, ["/system"], stable_ids=True))
            with boot(prod, code, variables, root/f"free-{free}", disk, sector,
                      f"working-copy-free-{free}-{sector}") as s:
                snapshot = disk.read_bytes()
                launch(s)
                s.command(f'fs.dir_replace(h,"old",{payload}); fs.dir_replace(h,"nested/start",{payload})', LUAU)
                s.command("fs.dir_seal(h)", LUAU)
                s.command(":quit", TOP, b"DRAFT_READY")
                if free == 2:
                    for _ in range(2):
                        s.command("working-copy save 7", TOP, b"reason=no-data-space")
                    s.command("working-copy status", TOP, b"no-saved-working-copy")
                    s.command("discard", TOP, b"draft discarded")
                    require(disk.read_bytes() == snapshot, "refused save changed disk bytes")
                else:
                    s.command("working-copy save 7", TOP, b"generation=0002")
                    snapshot = disk.read_bytes()
                    for _ in range(2):
                        s.command("working-copy publish 7", TOP, b"reason=no-data-space")
                        s.command("working-copy status", TOP, b"EIDOLON_WORKING_COPY_PENDING")
                    require(disk.read_bytes() == snapshot, "refused publish changed saved bytes or live tree")
                    s.command("working-copy drop", TOP, b"EIDOLON_WORKING_COPY_DROPPED")
                    s.command("working-copy status", TOP, b"no-saved-working-copy")
                s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
                launch(s)
                s.command('print(fs.dir_read(h,"old"),fs.dir_read(h,"nested/start"))', LUAU, b"original\tbefore\r\n")
                s.command(":quit", TOP, b"no sealed draft")
        print(f"M105 working copy refusals {sector}: wrong-kind drop, no-space save/publish PASS", flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", default="q35")
    p.add_argument("--build-dir", required=True, type=Path)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    for sector in (512,4096):
        exercise(args, code, variables, sector)
        uncertain_save_drop(args, code, variables, sector)
        uncertain_save_drop(args, code, variables, sector, parked=True)
        refusal_preserves_state(args, code, variables, sector)
