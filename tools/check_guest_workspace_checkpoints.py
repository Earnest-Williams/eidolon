#!/usr/bin/env python3
"""Cold reboot and broker-cut checks for one saved, unpublished workspace."""
import argparse
import os
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_directory_drafts import LUAU, SCOPE, audit
from check_guest_worker import TOP, boot
from check_guest_workspaces import launch, stage
from check_guest_packages import current
from check_trial import require
from inspect_efs import export
from mkefs import BLOCK, build_image

CHECKPOINT = "/system/native-workspace"


def check_state(root, disk, committed, generation, saved):
    audit(root, disk, committed, generation)
    _, files = current(disk)
    require((CHECKPOINT in files) == saved, "wrong durable checkpoint state")


def exercise(base, code, variables, sector):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    cuts = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    with TemporaryDirectory(prefix="eid-workspace-checkpoint-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling"},
                                     ["/system"]))
        with boot(prod, code, variables, root/"save", disk, sector, f"workspace-save-{sector}") as s:
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command("workspace status", TOP, b"no-saved-workspace")
            stage(s)
            original_root = disk.read_bytes()
            s.command("workspace status", TOP, b"no-saved-workspace")
            require(disk.read_bytes() == original_root, "status changed the disk without a checkpoint")
            s.command("workspace save 7", TOP, b"EIDOLON_WORKSPACE_SAVED")
            s.command("workspace status", TOP, b"EIDOLON_WORKSPACE_PENDING")
            check_state(root, disk, False, 3, True)
            committed_root = disk.read_bytes()
            # A second RAM workspace cannot overwrite or compete with the checkpoint.
            launch(s)
            s.command('fs.dir_replace(h,"old","wrong"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            out = s.command("workspace status", TOP, b"id=0000000000000007 generation=0003")
            require(b"EIDOLON_WORKSPACE_PENDING" in out, "status did not report the saved draft as pending")
            require(disk.read_bytes() == committed_root, "status changed the saved checkpoint")
            s.command("workspace publish 7", TOP, b"other-draft-pending")
            s.command("workspace drop", TOP, b"other-draft-pending")
            s.command("workspace save 8", TOP, b"checkpoint-exists")
            s.command("commit 7", TOP, b"saved workspace pending")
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
        with boot(prod, code, variables, root/"corrupt", corrupted, sector, f"workspace-corrupt-{sector}") as s:
            s.command("workspace status", TOP, b"checkpoint-unreadable")
            s.command("workspace publish 7", TOP, b"checkpoint-unreadable")
            require(corrupted.read_bytes() == bad, "damaged checkpoint allowed a write")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
        with boot(cuts, code, variables, root/"before", disk, sector, f"workspace-pre-cut-{sector}") as s:
            s.command("workspace status", TOP, b"id=0000000000000007 generation=0003")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            s.command("workspace publish 8", TOP, b"different-operation")
            check_state(root, disk, False, 3, True)
            s.command("fs-commit-cut-before", TOP, b"armed before publication")
            out = s.command("workspace publish 7", TOP, b"QUERY_REQUIRED")
            require(b"broker stopped before directory publication" in out, "pre-publication cut did not fire")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            check_state(root, disk, False, 3, True)
        with boot(cuts, code, variables, root/"after", disk, sector, f"workspace-post-cut-{sector}") as s:
            s.command("workspace status", TOP, b"EIDOLON_WORKSPACE_PENDING")
            s.command("fs-commit-cut-after", TOP, b"armed after commit")
            out = s.command("workspace publish 7", TOP, b"QUERY_REQUIRED")
            require(b"BROKER_REPLY_LOST" in out and b"EIDOLON_BROKER_SWITCH" in out, "post-cut missing")
            s.command("receipt 7", TOP, b"generation=0004 state=committed")
            check_state(root, disk, True, 4, False)
        with boot(prod, code, variables, root/"cold", disk, sector, f"workspace-post-cold-{sector}") as s:
            snap = disk.read_bytes()
            s.command("workspace publish 7", TOP, b"no-saved-workspace")
            s.command("receipt 7", TOP, b"generation=0004 state=committed")
            require(disk.read_bytes() == snap, "receipt lookup or absent checkpoint wrote to disk")
            check_state(root, disk, True, 4, False)
            launch(s)
            s.command('fs.dir_replace(h,"old",string.rep("x",4096)); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("workspace save 8", TOP, b"generation=0005")
            s.command("workspace publish 8", TOP, b"PUBLISHED generation=0006")
            s.command("workspace status", TOP, b"no-saved-workspace")
            launch(s)
            s.command('print(#fs.dir_read(h,"old"))', LUAU, b"4096\r\n")
            s.command(":quit", TOP, b"no sealed draft")
        with boot(cuts, code, variables, root/"stale", stale, sector, f"workspace-stale-{sector}") as s:
            launch(s)
            s.command('fs.dir_replace(h,"old","rebind"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("fs-dir-test-rebind", TOP, b"directory rebound")
            s.command("discard", TOP, b"draft discarded")
            snap = stale.read_bytes()
            s.command("workspace status", TOP, b"EIDOLON_WORKSPACE_STALE")
            s.command("workspace publish 7", TOP, b"stale-base")
            require(stale.read_bytes() == snap, "stale checkpoint wrote to disk")
            s.command("workspace drop", TOP, b"EIDOLON_WORKSPACE_DROPPED")
            s.command("workspace status", TOP, b"no-saved-workspace")
            s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            gen, files = current(stale)
            require(gen == 5 and CHECKPOINT not in files and SCOPE+"/new" not in files
                    and "/work/retired/new" not in files, "dropping checkpoint applied staged edits")
        print(f"M105 saved workspace {sector}: cold checkpoint, atomic consume and receipt, stale refusal PASS",
              flush=True)


def uncertain_save_drop(base, code, variables, sector):
    prod = argparse.Namespace(**vars(base), selector="guest-native-source", cpu="max")
    cuts = argparse.Namespace(**vars(base), selector="guest-native-broker-fs-test", cpu="max")
    with TemporaryDirectory(prefix="eid-workspace-fences-") as tmp:
        root = Path(tmp)
        disk = root/"disk.raw"
        disk.write_bytes(build_image(256, {SCOPE+"/old": b"original", SCOPE+"/nested/start": b"before",
                                          "/work/outside": b"untouched", "/work/project-other/file": b"sibling"},
                                     ["/system"]))
        with boot(prod, code, variables, root/"base", disk, sector, f"workspace-fence-base-{sector}") as s:
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED")
            s.command("fs-workspace-lost-select", TOP, b"unknown command")
            check_state(root, disk, False, 2, False)
        initial = disk.read_bytes()
        selected_checkpoint = root/"saved.raw"
        for fence in ("prepare", "select"):
            saved = fence == "select"
            image = root/f"save-{fence}.raw"
            image.write_bytes(initial)
            generation = 2+saved
            marker = b"EIDOLON_WORKSPACE_PENDING" if saved else b"no-saved-workspace"
            with boot(cuts, code, variables, root/f"save-{fence}", image, sector,
                      f"workspace-save-{fence}-{sector}") as s:
                stage(s)
                s.command(f"fs-workspace-lost-{fence}", TOP, b"armed save/drop fence")
                out = s.command("workspace save 7", TOP, b"EIDOLON_WORKSPACE_SAVE_UNKNOWN")
                selection = b"selection" if saved else b"prepare"
                require(b"lost "+selection+b" fence acknowledgement" in out, "wrong or missing save fault")
                check_state(root, image, False, generation, saved)
                # Prove disk lookup is not blocked by a retained RAM twin, and
                # a plain commit cannot publish the former in-memory batch.
                s.command("workspace status", TOP, marker)
                s.command("commit 7", TOP, b"NOT_PUBLISHED")
                s.command("receipt 7", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
                launch(s)
                s.command(":quit", TOP, b"no sealed draft")
            with boot(prod, code, variables, root/f"cold-save-{fence}", image, sector,
                      f"workspace-cold-save-{fence}-{sector}") as s:
                s.command("workspace status", TOP, marker)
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
            marker = b"EIDOLON_WORKSPACE_PENDING" if kept else b"no-saved-workspace"
            with boot(cuts, code, variables, root/f"drop-{fence}", image, sector,
                      f"workspace-drop-{fence}-{sector}") as s:
                s.command(f"fs-workspace-lost-{fence}", TOP, b"armed save/drop fence")
                out = s.command("workspace drop", TOP, b"EIDOLON_WORKSPACE_DROP_UNKNOWN")
                selection = b"prepare" if kept else b"selection"
                require(b"lost "+selection+b" fence acknowledgement" in out, "wrong or missing drop fault")
                check_state(root, image, False, generation, kept)
                s.command("workspace status", TOP, marker)
            with boot(prod, code, variables, root/f"cold-drop-{fence}", image, sector,
                      f"workspace-cold-drop-{fence}-{sector}") as s:
                s.command("workspace status", TOP, marker)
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
                    s.command("workspace publish 7", TOP, b"PUBLISHED generation=0004")
                    check_state(root, image, True, 4, False)
        print(f"M105 saved workspace fences {sector}: save/drop acknowledgement loss, cold root and no RAM twin PASS",
              flush=True)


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
