#!/usr/bin/env python3
"""Start a program stored in EidolonFS under the explicit start-up contract."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import tempfile
import time

from check_boot import firmware
from check_guest_native_source import frame_totals as _frame_totals, image_load_pages
from check_guest_worker import TOP, boot as _boot
from check_trial import require
from inspect_efs import evaluate, export
from mkefs import build_image
from replay_gate import Gate, flushed

PROGRAM = b"native> "
WRITE_AT_PATH = "/work/partial.txt"
WRITE_AT_ID = 17
WRITE_AT_ORIGINAL = b"prefix:--:suffix\n"
WRITE_AT_COMMITTED = b"prefix:XY:suffix\n"
WRITE_AT_ABORT_ID = 18
BOUNDARY_PATH = "/work/partial-boundary.txt"
BOUNDARY_ID = 19
BOUNDARY_OFFSET = 4095
BOUNDARY_ORIGINAL = (bytes((i * 37 + i // 251) & 255 for i in range(BOUNDARY_OFFSET)) +
                     b"56" + bytes(range(39, 3, -1)))
BOUNDARY_COMMITTED = BOUNDARY_ORIGINAL[:BOUNDARY_OFFSET] + b"XY" + BOUNDARY_ORIGINAL[BOUNDARY_OFFSET+2:]
MIB = 1024 * 1024
# What a program can map: [0x60800000, 0x80000000).
MEMORY_MAX = 504 * MIB
# launch-statics.elf declares 300 MiB of zero-filled statics.
STATICS = 300 * MIB
# Set by --replay: record every case that ends, then replay it (R3).
GATE = None


def boot(*args, **kwargs):
    return flushed(GATE, _boot(*args, **kwargs))


def frame_totals(s):
    """Under the gate, a deferred replay runs first, so its log is dropped
    and the resident is back at its baseline."""
    if GATE:
        GATE.flush(s)
    return _frame_totals(s)


def memory_report(s):
    """The frame summary, which names the recovery owner only if it holds frames."""
    return s.command("memory", TOP, b"frames total=")


def large_memory(s, baseline, smp, logical, image):
    """M1 full backing and M2 sparse reservations share the same limits."""
    # A stored program maps 400 MiB, writes and reads every page, and gives
    # it all back; one more page past the budget is refused.
    ended(s, f"run --memory {400 * MIB} --time 60000 /work/bin/launch-safe.elf map-big", 2, "exit",
          (b"LAUNCH BIG MAP 400 MIB WRITTEN READ RETURNED OK",))
    require(frame_totals(s) == baseline, "a 400 MiB launch did not return every frame")
    # Any page of the anonymous range maps; nothing outside it does.
    ended(s, f"run --memory {8 * MIB} /work/bin/launch-safe.elf map-anywhere", 2, "exit",
          (b"LAUNCH MAP ANYWHERE OK",))
    # Page tables that map nothing are given back: a small budget can map
    # and return a page in every part of the range, then map all of itself.
    ended(s, "run --memory 40960 --time 20000 /work/bin/launch-safe.elf map-hop", 2, "exit",
          (b"LAUNCH MAP HOP OK",))
    require(frame_totals(s) == baseline, "hopping maps left frames behind")
    # Zero-filled statics are anonymous memory under the budget.
    ended(s, f"run --memory {STATICS} --time 60000 /work/bin/statics.elf statics", 2, "exit",
          (b"LAUNCH STATICS 300 MIB ZERO WRITTEN READ OK",))
    refused(s, f"run --memory {STATICS - 4096} /work/bin/statics.elf statics", b"over-budget")
    refused(s, "run /work/bin/statics.elf statics", b"over-budget")
    require(frame_totals(s) == baseline, "a launch with large statics did not return every frame")
    # Physical exhaustion happens on a fault, not on a virtual reservation.
    demand = 500 * MIB
    out = ended(s, f"run --memory {demand} /work/bin/launch-safe.elf map-reserve", 2, "exit",
                (b"LAUNCH RESERVATION READY", b"LAUNCH RESERVATION TOUCHED 1 MIB",
                 b"EIDOLON_BACKING_RELEASE before=0000000000000001 peak=0000000000000100"))
    require(frame_totals(s) == baseline, f"a sparse launch leaked frames: {out!r}")
    ended(s, f"run --memory {STATICS} /work/bin/statics.elf statics-sparse", 2, "exit",
          (b"LAUNCH SPARSE STATICS READY",
           b"EIDOLON_BACKING_RELEASE before=0000000000000003 peak=0000000000000003"))
    for case, error in (("map-cold-unmapped", b"0006"), ("map-cold-nx", b"0014")):
        ended(s, f"run /work/bin/launch-safe.elf {case}", 0, "fault",
              (b"EIDOLON_GUEST_REVOKED fault=0e error=" + error,
               b"EIDOLON_BACKING_RELEASE before=0000000000000000 peak=0000000000000000"))
        require(frame_totals(s) == baseline, f"{case} allocated a frame")
    require(b"recovery" not in memory_report(s), "sparse mappings touched the recovery frames")
    if smp > 1:
        out = s.command(f"start --ap 1 --memory {STATICS} --time 15000 /work/bin/launch-safe.elf map-hold", TOP)
        job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
        require(job, f"the AP launch was not admitted: {out!r}")
        if b"LAUNCH RESERVATION TOUCHED 1 MIB" not in out:
            s.wait(b"LAUNCH RESERVATION TOUCHED 1 MIB")
        ended(s, f"run --memory {200 * MIB} /work/bin/launch-safe.elf map-reserve", 2, "exit",
              (b"LAUNCH RESERVATION TOUCHED 1 MIB",))
        require(b"recovery" not in memory_report(s), "overcommit touched the recovery frames")
        s.command("end " + job.group(1).decode(), TOP, b"reason=ended-by-console")
        require(frame_totals(s) == baseline, "overlapping reservations left frames behind")
    print(f"Q35 sparse memory {image} {logical}: 400 MiB round trip, 500 MiB reserved/1 MiB touched, 300 MiB statics, "
          "address protections PASS", flush=True)


def first_touch_oom(args, code, variables, root, disk, logical, label):
    small = argparse.Namespace(**{**vars(args), "memory": 256})
    demand = 500 * MIB
    with boot(small, code, variables, root, disk, logical, label+"-demand-oom") as s:
        baseline = frame_totals(s)
        out = ended(s, f"run --memory {demand} --time 60000 /work/bin/launch-safe.elf map-fill-to-oom",
                    0, "out-of-memory", (b"LAUNCH RESERVATION READY", b"EIDOLON_GUEST_REVOKED out-of-memory"))
        peak = re.search(rb"EIDOLON_BACKING_RELEASE before=[a-f0-9]+ peak=([a-f0-9]+)", out)
        require(peak and 128 * MIB // 4096 < int(peak.group(1), 16) < baseline[0],
                f"expected physical exhaustion after >128 MiB touched: {out!r}")
        require(b"recovery" not in memory_report(s), "physical exhaustion touched the recovery frames")
        require(frame_totals(s) == baseline, "a first-touch OOM left frames behind")
        ended(s, "run /work/bin/launch-safe.elf recovery", 2, "exit")
        require(frame_totals(s) == baseline, "the launch after OOM left frames behind")
    print(f"Q35 first-touch OOM {logical}: refused at pool limit, console and subsequent launch alive, full reclamation PASS",
          flush=True)


def ended(s, command, status, reason, expected=()):
    """Run one controller command and read its end line, not just its start."""
    command, original = GATE.command(s, command) if GATE else (command, None)
    out = s.command(command, TOP)
    if b"EIDOLON_LAUNCH_END" not in out and b"EIDOLON_BG_START" in out:
        out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
    require(b"EIDOLON_LAUNCH_END" in out, f"{command}: no end line in {out!r}")
    require(f"status={status} reason={reason}".encode() in out,
            f"{command}: expected status={status} reason={reason} in {out!r}")
    require(b"EIDOLON_GUEST_DRAFT_READY" not in out, f"{command}: a launch left a draft")
    for marker in expected:
        require(marker in out, f"{command}: {marker!r} not in {out!r}")
    if GATE:
        GATE.after(s, out, original)
    return out


def overlapped(s, command, status, reason, expected=()):
    """Two threads on two cores ran at the same time. Under emulation the
    overlap is opportunistic (the gate's two machines share the host's
    cores), so up to three runs may show it; each run must pass the rest."""
    for attempt in range(3):
        out = ended(s, command, status, reason, expected)
        if b"parallel-threads=1" in out:
            return out
    require(False, f"{command}: threads never ran in parallel in three runs: {out!r}")


def drafted(s, command, status, expected=()):
    """Run a launch that ends normally with a sealed draft for the controller."""
    command, original = GATE.command(s, command) if GATE else (command, None)
    out = s.command(command, TOP)
    require(f"EIDOLON_LAUNCH_END status={status} reason=exit".encode() in out,
            f"{command}: no normal end in {out!r}")
    require(b"EIDOLON_GUEST_DRAFT_READY" in out, f"{command}: no draft offered in {out!r}")
    for marker in expected:
        require(marker in out, f"{command}: {marker!r} not in {out!r}")
    if GATE:
        # A launch cannot start while a draft is held: replay this one once
        # the draft is settled (at the next case or frame count).
        GATE.after(s, out, original, deferred=True)
    return out


def write_grants(s, baseline):
    """A write grant stages one edit; only the controller publishes it."""
    grant = ("run --grant file:/work/out.txt,write:/work/out.txt /work/bin/launch.elf "
             "write-replace")
    before = generation(s)
    drafted(s, grant, 2,
            (b"LAUNCH CAPS console file write",
             b"LAUNCH WRITE STAGED REPLACED UNPUBLISHED original.\r\n",
             b"EIDOLON_LAUNCH_DRAFT op=replace bytes=18",
             b"EIDOLON_LAUNCH_DENIED op=write capability=file",
             b"EIDOLON_LAUNCH_DENIED op=write capability=bounds"))
    # A sealed draft holds the controller until it is decided.
    refused(s, "run /work/bin/launch.elf", b"worker-draft-pending")
    s.command("discard", TOP, b"draft discarded")
    require(generation(s) == before, "a discarded launch draft was published")
    drafted(s, grant, 2, (b"EIDOLON_LAUNCH_DRAFT op=replace bytes=18",))
    out = s.command("commit", TOP)
    require(b"EIDOLON_GUEST_PUBLISHED generation=" in out, f"launch draft not published: {out!r}")
    require(generation(s) > before, "the committed launch draft was not a new generation")
    ended(s, "run --grant file:/work/out.txt /work/bin/launch.elf", 1, "exit",
          (b"LAUNCH FILE written by launch. EOF\r\n",))
    # Any end other than a normal exit discards the staged edit.
    ended(s, "run --grant write:/work/out.txt /work/bin/launch.elf write-replace fault", 0, "fault",
          (b"LAUNCH WRITE STAGED REPLACED",))
    ended(s, "run /work/bin/launch.elf", 1, "exit")
    for grant in ("write:/system/private", "write:/work/absent", "write:/work/dir",
                  "write:/work/out.txt,write:/work/data.txt"):
        refused(s, f"run --grant {grant} /work/bin/launch.elf", b"capability-not-granted")
    refused(s, "run --grant spawn,write:/work/out.txt /work/bin/launch.elf",
            b"write-needs-foreground-launch")
    require(frame_totals(s) == baseline, "write grants leaked worker frames")


def write_at_grant(s, disk, baseline):
    run = (f"run --grant file:{WRITE_AT_PATH},write:{WRITE_AT_PATH} "
           "/work/bin/launch.elf")
    grant = f"{run} write-at"
    expected = (b"LAUNCH WRITE-AT UNPUBLISHED --\r\n",
                b"EIDOLON_LAUNCH_DRAFT op=write-at bytes=2")
    before = generation(s)
    original_disk = disk.read_bytes()
    drafted(s, grant, 2, expected)
    require(disk.read_bytes() == original_disk, "sealing write-at changed the disk")
    s.command("discard", TOP, b"draft discarded")
    require(generation(s) == before and disk.read_bytes() == original_disk,
            "discarding write-at changed the disk")
    ident = f"{WRITE_AT_ID:016x}"
    s.command(f"receipt {WRITE_AT_ID}", TOP, f"EIDOLON_NATIVE_FS_ABSENT id={ident}".encode())

    drafted(s, grant, 2, expected)
    require(disk.read_bytes() == original_disk, "restaging write-at changed the disk")
    published = f"EIDOLON_GUEST_PUBLISHED generation={before+1:04x} id={ident}".encode()
    s.command(f"commit {WRITE_AT_ID}", TOP, published)
    require(generation(s) == before + 1, "write-at did not publish exactly one generation")
    receipt = f"EIDOLON_NATIVE_FS_RECEIPT id={ident} generation={before+1:04x}".encode()
    s.command(f"receipt {WRITE_AT_ID}", TOP, receipt)
    ended(s, f"run --grant file:{WRITE_AT_PATH} /work/bin/launch.elf", 1, "exit",
          (b"LAUNCH FILE prefix:XY:suffix. EOF\r\n",))
    committed_disk = disk.read_bytes()
    published_read = (b"LAUNCH WRITE-AT UNPUBLISHED XY\r\n",
                      b"EIDOLON_LAUNCH_DRAFT op=write-at bytes=2")
    drafted(s, grant, 2, published_read)
    s.command(f"commit {WRITE_AT_ID}", TOP, receipt)
    require(disk.read_bytes() == committed_disk, "receipt replay rewrote the disk")
    drafted(s, f"{run} write-at-shifted", 2,
            (b"LAUNCH WRITE-AT UNPUBLISHED Y:\r\n",
             b"EIDOLON_LAUNCH_DRAFT op=write-at bytes=2"))
    s.command(f"commit {WRITE_AT_ID}", TOP, f"EIDOLON_NATIVE_FS_CONFLICT id={ident}".encode())
    require(disk.read_bytes() == committed_disk, "offset conflict rewrote the disk")
    s.command("discard", TOP, b"draft discarded")
    s.command(f"receipt {WRITE_AT_ID}", TOP, receipt)
    require(generation(s) == before + 1 and disk.read_bytes() == committed_disk,
            "write-at conflict changed the original publication")
    require(frame_totals(s) == baseline, "write-at leaked worker frames")
    return receipt


def write_at_aborts(s, disk, baseline):
    before = generation(s)
    original_disk = disk.read_bytes()
    grant = (f"--grant file:{WRITE_AT_PATH},write:{WRITE_AT_PATH} "
             "/work/bin/launch.elf write-at-shifted")
    staged = b"LAUNCH WRITE-AT UNPUBLISHED Y:\r\n"
    for command, reason, expected in (
        (f"run {grant} fault", "fault", (staged, b"EIDOLON_GUEST_REVOKED fault=06")),
        (f"run --time 500 {grant} spin", "timeout", (staged,)),
    ):
        ended(s, command, 0, reason, expected)
        s.command(f"commit {WRITE_AT_ABORT_ID}", TOP, b"EIDOLON_NATIVE_FS_NOT_PUBLISHED")
        s.command(f"receipt {WRITE_AT_ABORT_ID}", TOP,
                  f"EIDOLON_NATIVE_FS_ABSENT id={WRITE_AT_ABORT_ID:016x}".encode())
        require(frame_totals(s) == baseline and generation(s) == before and
                disk.read_bytes() == original_disk, f"write-at {reason} changed frames or storage")


def write_at_boundary(s, disk, baseline):
    before = generation(s)
    original_disk = disk.read_bytes()
    grant = (f"run --grant file:{BOUNDARY_PATH},write:{BOUNDARY_PATH} "
             "/work/bin/launch.elf write-at-boundary")
    drafted(s, grant, 2,
            (b"LAUNCH WRITE-AT UNPUBLISHED 56\r\n",
             b"EIDOLON_LAUNCH_DRAFT op=write-at bytes=2"))
    require(disk.read_bytes() == original_disk, "sealing a cross-block write changed the disk")
    ident = f"{BOUNDARY_ID:016x}"
    s.command(f"commit {BOUNDARY_ID}", TOP,
              f"EIDOLON_GUEST_PUBLISHED generation={before+1:04x} id={ident}".encode())
    receipt = f"EIDOLON_NATIVE_FS_RECEIPT id={ident} generation={before+1:04x}".encode()
    s.command(f"receipt {BOUNDARY_ID}", TOP, receipt)
    require(generation(s) == before + 1 and frame_totals(s) == baseline,
            "cross-block write changed the wrong generation or leaked frames")
    return receipt


def check_published_bytes(disk, destination, path, expected):
    with disk.open("rb") as f:
        image = evaluate(f)
        bank = next((b for b in image["banks"] if b["valid"] and
                     b["generation"] == image["selected"]), None)
        require(bank is not None, f"write-at image has no selected bank: {image['selection_reason']}")
        require(path in bank["files"], f"write-at lost {path}")
        export(f, bank["files"][path], destination)
    require(destination.read_bytes() == expected, f"write-at committed wrong bytes in {path}")


def refused(s, command, reason):
    out = s.command(command, TOP)
    require(b"EIDOLON_LAUNCH_REFUSED" in out and b"reason=" + reason in out,
            f"{command}: expected reason={reason.decode()} in {out!r}")
    require(b"EIDOLON_LAUNCH_BEGIN" not in out, f"{command}: a refused file was loaded")
    return out


def generation(s):
    out = s.command("generation", TOP)
    row = re.search(rb"generation ([0-9a-f]{4})", out)
    require(row is not None, f"missing generation: {out!r}")
    return int(row.group(1), 16)


def exercise(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid-m107-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        program = (args.build_dir / "guest/launch-user.elf").read_bytes()
        payloads = {
            "/work/bin/launch.elf": program,
            "/work/bin/launch-safe.elf": program,
            "/work/bin/statics.elf": (args.build_dir / "guest/launch-statics.elf").read_bytes(),
            "/work/bin/truncated.elf": program[:64],
            "/work/bin/malformed.elf": b"not an ELF at all" * 8,
            "/work/data.txt": b"granted bytes\n",
            "/work/dir/a.txt": b"alpha bytes\n",
            "/work/out.txt": b"original\n",
            WRITE_AT_PATH: WRITE_AT_ORIGINAL,
            BOUNDARY_PATH: BOUNDARY_ORIGINAL,
            "/work/dir/sub/b.txt": b"beta bytes\n",
            "/system/private": b"not guest readable",
        }
        disk.write_bytes(build_image(192, payloads, stable_ids=True))
        label = f"m107-{args.image}-{sector}"
        write_at_receipt = boundary_receipt = None
        # (a) a valid program runs with its arguments and starts with the
        # default grant: console output only.
        with boot(args, code, variables, root / "live", disk, sector, label + "-live") as s:
            # New volumes start with stable identities, so a pin needs no
            # preparation and enabling them again publishes nothing.
            s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED already")
            if args.image == "guest-native-smp-probe":
                probe = f"EIDOLON_AP_PROBE expected={args.smp:02x} online={args.smp:02x}".encode()
                require(probe in s.log, f"APs did not boot: {s.log[:5000]!r}")
            baseline = frame_totals(s)
            ended(s, "run /work/bin/launch.elf alpha beta", 3, "exit",
                  (b"LAUNCH ARGS 3 /work/bin/launch.elf alpha beta",
                   b"LAUNCH TIME 2000 MEMORY 1048576",
                   b"LAUNCH CAPS console",
                   b"LAUNCH CLOCK DENIED", b"LAUNCH INPUT DENIED",
                   b"LAUNCH RANDOM DENIED", b"LAUNCH FILE DENIED",
                   b"LAUNCH MAP OK", b"LAUNCH EXIT 3"))
            require(frame_totals(s) == baseline, "a normal exit leaked worker frames")
            # An explicit grant adds authority and nothing else.
            ended(s, "run --grant clock,file:/work/data.txt /work/bin/launch.elf", 1, "exit",
                  (b"LAUNCH ARGS 1 /work/bin/launch.elf",
                   b"LAUNCH CAPS console clock file",
                   b"LAUNCH CLOCK OK", b"LAUNCH FILE granted bytes. EOF\r\n"))
            require(frame_totals(s) == baseline, "a granted launch leaked worker frames")
            # A directory grant lists and opens only beneath its directory,
            # and the resident refuses every escape and every stray handle.
            ended(s, "run --grant dir:/work/dir /work/bin/launch.elf", 1, "exit",
                  (b"LAUNCH CAPS console dir", b"LAUNCH FILE DENIED",
                   b"LAUNCH DIR ENTRY a.txt file 12", b"LAUNCH DIR ENTRY sub dir 0",
                   b"LAUNCH DIR ENTRY END 2",
                   b"LAUNCH DIR SUB b.txt file 11", b"LAUNCH DIR SUB END 1",
                   b"LAUNCH DIR READ a.txt alpha bytes.\r\n",
                   b"LAUNCH DIR READ sub/b.txt beta bytes.\r\n",
                   b"LAUNCH DIR REFUSED 8",
                   b"EIDOLON_LAUNCH_DENIED op=dir capability=path",
                   b"EIDOLON_LAUNCH_DENIED op=dir capability=directory",
                   b"EIDOLON_LAUNCH_DENIED op=dir-open capability=file"))
            require(frame_totals(s) == baseline, "a directory grant leaked worker frames")
            # At most four files opened through the grant are held at once;
            # closing one makes room, and handles are never reused.
            ended(s, "run --grant dir:/work/dir /work/bin/launch.elf dir-limit", 2, "exit",
                  (b"LAUNCH DIR LIMIT CLOSE REOPEN OK",
                   b"EIDOLON_LAUNCH_DENIED op=dir-open capability=open-limit",
                   b"EIDOLON_LAUNCH_DENIED op=close capability=file"))
            require(frame_totals(s) == baseline, "held directory files leaked frames")
            for grant in ("dir:/system", "dir:/work/absent", "dir:/work/data.txt",
                          "dir:/work/dir/", "dir:/work/dir,dir:/work/bin"):
                refused(s, f"run --grant {grant} /work/bin/launch.elf", b"capability-not-granted")
            # Write grants need the brokered filesystem and a foreground run.
            if args.image == "guest-native-source":
                write_grants(s, baseline)
                write_at_receipt = write_at_grant(s, disk, baseline)
                write_at_aborts(s, disk, baseline)
                boundary_receipt = write_at_boundary(s, disk, baseline)
            elif args.image == "guest-native-launch":
                refused(s, "run --grant write:/work/out.txt /work/bin/launch.elf",
                        b"capability-not-granted")
            else:
                # A multiprocessor kernel runs a plain write-granted run in
                # the foreground (workbench U5); a job cannot hold the draft.
                refused(s, "start --grant write:/work/out.txt /work/bin/launch.elf",
                        b"write-needs-foreground-launch")
            ended(s, "run /work/bin/launch.elf user-gs", 2, "exit",
                  (b"LAUNCH USER GS TRAP OK",))
            require(frame_totals(s) == baseline, "a user GS change damaged context return")
            # (b) the resident, not the program, refuses an ungranted capability.
            ended(s, "run /work/bin/launch.elf force-clock force-input force-key force-storage", 5, "exit",
                  (b"LAUNCH FORCE CLOCK REFUSED", b"LAUNCH FORCE INPUT REFUSED",
                   b"LAUNCH FORCE KEY REFUSED", b"LAUNCH FORCE STORAGE DENIED",
                   b"EIDOLON_LAUNCH_DENIED op=clock capability=clock",
                   b"EIDOLON_LAUNCH_DENIED op=input capability=input",
                   b"EIDOLON_LAUNCH_DENIED op=key capability=input",
                   b"EIDOLON_LAUNCH_DENIED op=service capability=path"))
            # A launch cannot ask the console to publish: no prompt is shown.
            out = ended(s, "run /work/bin/launch.elf force-publish", 2, "exit",
                        (b"LAUNCH FORCE PUBLISH REFUSED",
                         b"EIDOLON_LAUNCH_DENIED op=publish capability=controller"))
            require(b"publish? [y/N]" not in out and b"EIDOLON_PUBLISH_REQUEST" not in out,
                    f"a launch reached the publish prompt: {out!r}")
            # Refused publishes renew nothing, and output is a rate, not a
            # total: 100 KiB around refusals is paced, not cut off
            # (check_guest_launch_rates.py tests the pacing itself).
            out = ended(s, "run /work/bin/launch.elf publish-flood", 2, "exit",
                        (b"LAUNCH PUBLISH FLOOD PACED",))
            require(b"publish? [y/N]" not in out, f"a flood reached the publish prompt: {out[-600:]!r}")
            require(frame_totals(s) == baseline, "a publish flood leaked worker frames")
            # Resident lines never share a row with the program's text.
            require(b"REFUSEDEIDOLON" not in s.log and b"DENIEDEIDOLON" not in s.log,
                    "a resident log line ran into program output")
            require(frame_totals(s) == baseline, "a denied capability leaked worker frames")
            refused(s, "run --grant file:/system/private /work/bin/launch.elf",
                    b"capability-not-granted")
            refused(s, "run --grant disk /work/bin/launch.elf", b"capability-not-granted")
            refused(s, "run --grant file:/work/absent /work/bin/launch.elf",
                    b"capability-not-granted")
            # Outside /work/ is refused before storage is touched at all.
            refused(s, "run /system/private", b"path-outside-work")
            refused(s, "run --grant file:/work/data.txt /work/bin/launch.elf " + "a" * 65,
                    b"over-budget")
            refused(s, "run /work/bin/launch.elf " + " ".join("abcdefgh"), b"over-budget")
            refused(s, f"run --memory {MEMORY_MAX + 1} /work/bin/launch.elf", b"over-budget")
            refused(s, "run --time 60001 /work/bin/launch.elf", b"over-budget")
            refused(s, "run --time soon /work/bin/launch.elf", b"invalid-option")
            refused(s, "run --time 0 /work/bin/launch.elf", b"invalid-option")
            # (c) a truncated or malformed file is never mapped or entered.
            refused(s, "run /work/bin/truncated.elf", b"unsupported-layout")
            refused(s, "run /work/bin/malformed.elf", b"unsupported-layout")
            refused(s, "run /work/bin/absent.elf", b"file-unavailable")
            # The fault fixtures exist only in the dedicated test image; the
            # default image runs every other case.
            if args.fixtures:
                # A file that changes between the check and the load is refused,
                # and the rebind itself is a real publication.
                before = generation(s)
                s.command("launch-cut-rebind", TOP)
                out = refused(s, "run /work/bin/launch.elf", b"changed-since-check")
                require(b"EIDOLON_LAUNCH_FIXTURE rebound" in out, "the rebind fixture did not publish")
                require(b"LAUNCH ARGS" not in out, "a changed file was entered")
                require(generation(s) > before, "the changed file was not a new generation")
                if GATE:
                    GATE.leak(s, "run /work/bin/launch-safe.elf leak")
                s.command("launch-cut-read", TOP, b"EIDOLON_LAUNCH_FIXTURE armed segment read failure")
                ended(s, "run /work/bin/launch-safe.elf", 0, "storage-error")
                require(frame_totals(s) == baseline, "partial segment read leaked worker frames")
                ended(s, "run /work/bin/launch-safe.elf recovery", 2, "exit")
                require(frame_totals(s) == baseline, "post-I/O recovery launch leaked frames")
                # A file opened through a directory grant is pinned at open:
                # a replacement published after it is seen only by a new open.
                s.command("launch-cut-dir-replace", TOP, b"armed replace after directory open")
                ended(s, "run --grant dir:/work/dir /work/bin/launch-safe.elf dir-pin", 2, "exit",
                      (b"EIDOLON_LAUNCH_FIXTURE dir-replaced\r\n",
                       b"LAUNCH DIR PIN KEPT NEWER OPEN SEES NEW"))
                # Moving the granted directory ends the grant's reach; a file
                # already open stays readable.
                s.command("launch-cut-dir-move", TOP, b"armed move of the granted directory")
                ended(s, "run --grant dir:/work/dir /work/bin/launch-safe.elf dir-stale", 2, "exit",
                      (b"EIDOLON_LAUNCH_FIXTURE dir-moved\r\n",
                       b"LAUNCH DIR STALE REFUSED OPEN FILE KEPT",
                       b"EIDOLON_LAUNCH_DENIED op=dir capability=stale-directory"))
                refused(s, "run --grant dir:/work/dir /work/bin/launch-safe.elf", b"capability-not-granted")
                require(frame_totals(s) == baseline, "directory fixtures leaked frames")
            snapshot = disk.read_bytes()
            # Every refusal above left the image, stack, mailbox and page
            # tables back at the resident baseline, and never ran the file.
            require(frame_totals(s) == baseline, "a refused launch took frames")
            # (d) exit, fault, timeout and memory exhaustion all return every
            # frame: the receipt names each cause.
            ended(s, "run --time 100 /work/bin/launch-safe.elf spin", 0, "timeout")
            require(frame_totals(s) == baseline, "a timeout leaked worker frames")
            ended(s, "run /work/bin/launch-safe.elf fault", 0, "fault",
                  (b"EIDOLON_GUEST_REVOKED fault=06",))
            require(frame_totals(s) == baseline, "a fault leaked worker frames")
            # The memory budget refuses a map; the program sees the failure
            # and carries on, and the receipt counts the refusals.
            ended(s, "run --memory 0 /work/bin/launch-safe.elf", 1, "exit",
                  (b"LAUNCH MAP DENIED", b"maps-denied=1"))
            require(frame_totals(s) == baseline, "a memory-limited launch leaked worker frames")
            ended(s, "run /work/bin/launch-safe.elf oom", 7, "exit",
                  (b"LAUNCH OOM MAPPED 256 THEN REFUSED REFUND OK", b"LAUNCH MAP DENIED",
                   b"maps-denied=2"))
            require(frame_totals(s) == baseline, "an exhausted map budget leaked worker frames")
            receipts = s.command("launch receipts", TOP)
            for cause in (b"reason=timeout", b"reason=fault", b"reason=exit maps-denied=2"):
                require(cause in receipts, f"receipts missing {cause!r}: {receipts!r}")
            cmd = "run --grant input --memory 8192 /work/bin/launch-safe.elf input-oom"
            if args.image == "guest-native-smp-probe":
                out = s.command(cmd, TOP)
                job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                require(job is not None, f"interactive launch not queued: {out!r}")
                if b"EIDOLON_JOB_INPUT line requested" not in out:
                    s.wait(b"EIDOLON_JOB_INPUT line requested")
                waiting = s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                halts = re.search(rb"idle-halts=(\d+)", waiting)
                require(halts is not None and int(halts.group(1)) > 0, repr(waiting))
                time.sleep(0.03)
                held = s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                later = re.search(rb"idle-halts=(\d+)", held)
                require(later and int(later.group(1)) > int(halts.group(1)),
                        f"console did not sleep while the only job waited for input: {held!r}")
                out = s.command("input " + job.group(1).decode() + " next", TOP)
                if b"EIDOLON_LAUNCH_END" not in out:
                    out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
            else:
                s.command(cmd, b"eid-c> ")
                out = s.command("next", TOP)
            require(b"LAUNCH BUDGET AFTER INPUT KEPT" in out and b"status=2 reason=exit" in out,
                    f"an input line refreshed the launch memory budget: {out!r}")
            require(frame_totals(s) == baseline, "an input launch leaked worker frames")
            # Waiting for input does not outlive the time budget.
            ended(s, "run --grant input --time 300 /work/bin/launch-safe.elf input-oom", 0, "timeout")
            require(frame_totals(s) == baseline, "a timed-out input wait leaked worker frames")
            ended(s, "run --grant spawn,clock,random,file:/work/bin/launch-safe.elf,file:/work/data.txt "
                  "--memory 8388608 --time 5000 /work/bin/launch-safe.elf process-tree", 2, "exit",
                  (b"PROCESS SUBSET EXIT STALE OK", b"PROCESS FAULT OOM OK",
                   b"PROCESS PREEMPT AND WAIT OK", b"PROCESS TREE END RESTORED OK"))
            require(frame_totals(s) == baseline, "a completed process tree leaked frames")
            out = ended(s, "run --grant spawn,random,file:/work/bin/launch-safe.elf "
                        "--memory 8388608 --time 5000 /work/bin/launch-safe.elf parent-exit", 2, "exit",
                        (b"PROCESS PARENT EXITS WITH DESCENDANTS",))
            require(out.count(b"EIDOLON_CONTROL_FRAMES_RELEASE") == 3,
                    "parent exit did not retire exactly three address spaces")
            require(frame_totals(s) == baseline, "a parent exit left descendant frames")
            ended(s, "run --grant threads,clock,file:/work/data.txt --memory 147456 "
                  "--time 4000 /work/bin/launch-safe.elf thread-test", 2, "exit",
                  (b"THREAD SHARED MEMORY MAILBOX SLOTS BUDGET OK",))
            require(frame_totals(s) == baseline, "secondary thread stacks or mailboxes leaked")
            ended(s, "run --grant threads --time 4000 /work/bin/launch-safe.elf thread-fault", 0, "fault",
                  (b"EIDOLON_GUEST_REVOKED fault=06",))
            require(frame_totals(s) == baseline, "a thread fault left its sandbox's frames live")
            large_memory(s, baseline, args.smp if args.image == "guest-native-smp-probe" else 1, sector, args.image)
            if args.image == "guest-native-smp-probe":
                if args.smp == 1:
                    refused(s, "run --ap 1 /work/bin/launch-safe.elf", b"application-processor-unavailable")
                else:
                    ap = args.smp - 1
                    ended(s, f"run --ap {ap} /work/bin/launch-safe.elf which-cpu", 2, "exit",
                          # The virtual profile (R4) names no core; the kernel's line does.
                          (b"LAUNCH LOCAL APIC 0\r", b"EIDOLON_NATIVE_AP_EXEC slot=%02x" % ap))
                    out = ended(s, "run --ap 1 --grant clock /work/bin/launch-safe.elf local-calls",
                                2, "exit", (b"LAUNCH LOCAL FAST CALLS OK",))
                    local = re.search(rb"ap-local-calls=(\d+)", out)
                    # Recording costs kernel time on every resume, so under the
                    # replay gate a slice can end before all forty calls.
                    require(local is not None and int(local.group(1)) >= (20 if GATE else 40), repr(out))
                    ended(s, "run --ap 1 /work/bin/launch-safe.elf fault", 0, "fault",
                          (b"EIDOLON_GUEST_REVOKED fault=06",))
                    ended(s, "run --ap 1 --time 120 /work/bin/launch-safe.elf spin", 0, "timeout",
                          (b"EIDOLON_NATIVE_AP_EXEC",))
                    ended(s, "run --child-ap 1 --grant spawn,clock,random,file:/work/bin/launch-safe.elf,"
                          "file:/work/data.txt --memory 8388608 --time 5000 /work/bin/launch-safe.elf "
                          "process-tree", 2, "exit", (b"EIDOLON_NATIVE_AP_EXEC",
                                                   b"PROCESS PREEMPT AND WAIT OK",
                                                   b"PROCESS TREE END RESTORED OK"))
                require(frame_totals(s) == baseline, "a pinned AP launch left worker frames")
                if args.smp >= 4 and sector == 512:
                    ended(s, "run --ap 1 --time 5000 --grant threads /work/bin/launch-safe.elf "
                          "capacity-threads", 2, "exit", (b"CAPACITY SIX THREADS OK",))
                    ended(s, "run --child-ap 1 --time 14000 --memory 16777216 --grant "
                          "spawn,random,file:/work/bin/launch-safe.elf /work/bin/launch-safe.elf "
                          "capacity-children", 2, "exit", (b"CAPACITY EIGHT CHILDREN OK",))
                    jobs = []
                    for _ in range(8):
                        out = s.command("start --ap 1 --memory 0 --time 8000 /work/bin/launch-safe.elf "
                                        "spin", TOP)
                        job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                        require(job is not None, f"job capacity not available: {out!r}")
                        jobs.append(job.group(1).decode())
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=8")
                    refused(s, "start --ap 1 --memory 0 /work/bin/launch-safe.elf", b"background-slots")
                    for job in jobs:
                        s.command(f"end {job}", TOP, b"reason=ended-by-console")
                    require(frame_totals(s) == baseline, "capacity tests left backing frames")
                if args.smp > 1:
                    out = s.command("start --ap 1 --time 5000 /work/bin/launch-safe.elf spin", TOP)
                    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                    require(job is not None, f"no background job: {out!r}")
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                    generation(s)
                    out = s.command("end " + job.group(1).decode(), TOP)
                    require(b"reason=ended-by-console" in out, f"no background end: {out!r}")
                    require(frame_totals(s) == baseline, "background end left backing frames")

                    revoke_at = len(s.log)
                    out = s.command("start --ap 1 --time 5000 --grant file:/work/data.txt "
                                    "/work/bin/launch-safe.elf revoke-test", TOP)
                    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                    require(job is not None, f"no revocation job: {out!r}")
                    if b"FILE BEFORE LIVE REVOKE" not in out:
                        s.wait(b"FILE BEFORE LIVE REVOKE")
                    out = s.command(f"revoke {job.group(1).decode()} 1", TOP, b"EIDOLON_BG_GRANT_REVOKED")
                    if b"FILE REFUSED AFTER LIVE REVOKE" not in s.log[revoke_at:]:
                        s.wait(b"FILE REFUSED AFTER LIVE REVOKE")
                    if b"EIDOLON_LAUNCH_END status=2 reason=exit" not in s.log[revoke_at:]:
                        s.wait(b"EIDOLON_LAUNCH_END status=2 reason=exit")
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
                    require(frame_totals(s) == baseline, "live revoke leaked frames")
                    # Revoking a directory grant revokes the files opened through it.
                    revoke_at = len(s.log)
                    out = s.command("start --ap 1 --time 5000 --grant dir:/work/dir "
                                    "/work/bin/launch-safe.elf dir-revoke", TOP)
                    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                    require(job is not None, f"no directory revocation job: {out!r}")
                    if b"DIR BEFORE LIVE REVOKE" not in s.log[revoke_at:]:
                        s.wait(b"DIR BEFORE LIVE REVOKE")
                    s.command(f"revoke {job.group(1).decode()} 1", TOP, b"EIDOLON_BG_GRANT_REVOKED")
                    if b"DIR REFUSED AFTER LIVE REVOKE" not in s.log[revoke_at:]:
                        s.wait(b"DIR REFUSED AFTER LIVE REVOKE")
                    if b"EIDOLON_LAUNCH_END status=2 reason=exit" not in s.log[revoke_at:]:
                        s.wait(b"EIDOLON_LAUNCH_END status=2 reason=exit")
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
                    require(frame_totals(s) == baseline, "directory revoke leaked frames")
                    # It also reaches a file passed to a child after the opener closed it.
                    revoke_at = len(s.log)
                    out = s.command("start --ap 1 --time 6000 --memory 8388608 --grant "
                                    "spawn,file:/work/bin/launch-safe.elf,dir:/work/dir "
                                    "/work/bin/launch-safe.elf dir-revoke-child", TOP)
                    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                    require(job is not None, f"no child revocation job: {out!r}")
                    if b"DIR CHILD HOLDS OPENED FILE" not in s.log[revoke_at:]:
                        s.wait(b"DIR CHILD HOLDS OPENED FILE")
                    s.command(f"revoke {job.group(1).decode()} 2", TOP, b"EIDOLON_BG_GRANT_REVOKED")
                    if b"DIR REVOKE REACHED CHILD" not in s.log[revoke_at:]:
                        s.wait(b"DIR REVOKE REACHED CHILD")
                    if b"EIDOLON_LAUNCH_END status=2 reason=exit" not in s.log[revoke_at:]:
                        s.wait(b"EIDOLON_LAUNCH_END status=2 reason=exit")
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
                    require(frame_totals(s) == baseline, "child directory revoke leaked frames")

                    out = s.command("pool show", TOP, b"EIDOLON_POOL_CORES usable=")
                    topology = re.search(rb"usable=([0-9a-f]{2})", out)
                    require(topology is not None and int(topology.group(1),16) >= 2,
                            f"no usable worker physical core: {out!r}")
                    s.command("pool dedicated 1 1", TOP, b"EIDOLON_POOL_REFUSED")
                    s.command("pool dedicated 1 2 isolated", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                    out = ended(s, "run --pool 1 /work/bin/launch-safe.elf which-cpu", 2, "exit",
                                (b"LAUNCH LOCAL APIC 0\r", b"ap-mask=02"))
                    require(b"borrowed=" not in out, f"isolated job borrowed: {out!r}")
                    if args.smp >= 4:
                        out = s.command("start --pool 1 --time 5000 /work/bin/launch-safe.elf spin", TOP)
                        job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                        require(job is not None, f"no background pool job: {out!r}")
                        s.command("pool weight " + job.group(1).decode() + " 3", TOP,
                                  b"EIDOLON_POOL_CHANGED weight")
                        s.command("pool dedicated 1 4 isolated", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                        for _ in range(4):
                            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                        out = s.command("end " + job.group(1).decode(), TOP)
                        require(b"reason=ended-by-console" in out and b"ap-mask=06" in out and
                                b"borrowed=" not in out, f"live dedicated move not verified: {out!r}")
                    if args.smp >= 4:
                        s.command("pool dedicated 1 6 isolated", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                        overlapped(s, "run --pool 1 --grant threads,clock,file:/work/data.txt --memory 147456 "
                                   "--time 4000 /work/bin/launch-safe.elf thread-test", 2, "exit",
                                   (b"THREAD SHARED MEMORY MAILBOX SLOTS BUDGET OK", b"ap-mask=06"))
                        overlapped(s, "run --pool 1 --grant threads --memory 262144 --time 4000 "
                                   "/work/bin/launch-safe.elf thread-unmap", 0, "fault",
                                   (b"THREAD READERS LIVE", b"EIDOLON_GUEST_REVOKED fault=0e"))
                        require(frame_totals(s) == baseline, "a live unmap left address-space leases")

                    if args.smp >= 4:
                        ended(s, "run --pool 1 --grant spawn,file:/work/bin/launch-safe.elf "
                              "--memory 4194304 --time 4000 /work/bin/launch-safe.elf subpool", 2, "exit",
                              (b"SUBPOOL CHILD APIC 0\r", b"EIDOLON_NATIVE_AP_EXEC slot=02 child",
                               b"SUBPOOL EXCESS REFUSED CHILD EXIT OK"))
                    s.command("pool drop 1", TOP, b"EIDOLON_POOL_CHANGED drop")
                    s.command("pool shared 2", TOP, b"EIDOLON_POOL_CHANGED shared")
                    s.command("pool quota 2 500 fixed", TOP, b"EIDOLON_POOL_CHANGED quota")
                    s.command("pool quota 3 501 fixed", TOP, b"EIDOLON_POOL_REFUSED")
                    out = ended(s, "run --pool 2 --time 450 /work/bin/launch-safe.elf spin", 0, "timeout",
                                (b"ap-mask=02",))
                    ticks = re.search(rb"ap-ticks=(\d+)", out)
                    require(ticks is not None and 2500000 < int(ticks.group(1)) <= 18750000,
                            f"quota use outside expected ticks: {out!r}")
                    ended(s, "run --pool 2 --grant spawn,file:/work/bin/launch-safe.elf "
                          "--memory 4194304 --time 4000 /work/bin/launch-safe.elf quota-subpool", 2, "exit",
                          (b"SUBPOOL QUOTA EXCESS REFUSED CHILD EXIT OK",))
                    s.command("pool quota 3 500 fixed", TOP, b"EIDOLON_POOL_CHANGED quota")
                    offset = len(s.log)
                    for pool_id in (2, 3):
                        s.command(f"start --pool {pool_id} --time 700 /work/bin/launch-safe.elf spin",
                                  TOP, b"EIDOLON_BG_START")
                    while len(re.findall(rb"EIDOLON_LAUNCH_END [^\r]+ap-ticks=\d+[^\r]*receipt=", s.log[offset:])) < 2:
                        s.wait(b" receipt=")
                    s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
                    charges = re.findall(rb"EIDOLON_LAUNCH_END [^\r]+ap-ticks=(\d+)", s.log[offset:])
                    require(len(charges)==2 and all(7000000 < int(t) <= 28125000 for t in charges),
                            f"contended quotas did not have bounded service: {charges!r}")
                    s.command("pool drop 2", TOP, b"EIDOLON_POOL_CHANGED drop")
                    s.command("pool drop 3", TOP, b"EIDOLON_POOL_CHANGED drop")
                    s.command("pool shared 0", TOP, b"EIDOLON_POOL_CHANGED shared")
                    if args.smp >= 4:
                        s.command("pool dedicated 1 2", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                        s.command("pool dedicated 2 4 lend", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                        s.command("pool dedicated 3 8 isolated", TOP, b"EIDOLON_POOL_CHANGED dedicated")
                        offset = len(s.log)
                        borrowers = []
                        for _ in range(2):
                            out = s.command("start --pool 1 --time 5000 /work/bin/launch-safe.elf spin", TOP)
                            m = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                            require(m is not None, f"borrower not admitted: {out!r}")
                            borrowers.append(m.group(1).decode())
                        if b"EIDOLON_POOL_BORROW slot=02" not in s.log[offset:]:
                            s.wait(b"EIDOLON_POOL_BORROW slot=02")
                        out = ended(s, "run --pool 2 --time 1000 /work/bin/launch-safe.elf which-cpu", 2,
                                    "exit", (b"LAUNCH LOCAL APIC 0\r", b"ap-mask=04"))
                        require(b"borrowed=" not in out, "the owner ran outside its reclaimed core")
                        observed_loan = False
                        for ident in borrowers:
                            out = s.command(f"end {ident}", TOP)
                            mask = re.search(rb"ap-mask=([0-9a-f]{2})", out)
                            require(b"reason=ended-by-console" in out and mask is not None and
                                    not (int(mask.group(1),16) & 8),
                                    f"borrower escaped or could not retire: {out!r}")
                            observed_loan |= b"borrowed=" in out
                        require(observed_loan, "no dedicated loan was billed")
                    require(frame_totals(s) == baseline, "pool jobs left worker frames")
            # Nothing a program did reached storage: no publication, no draft.
            require(disk.read_bytes() == snapshot, "a launch wrote to the filesystem")
            if args.fixtures:  # the test image embeds the ABI probe, not Luau
                s.command("eid", PROGRAM, b"EIDOLON_NATIVE_ABI CPL3")
                s.command("exit", TOP, b"no sealed draft")
                require(frame_totals(s) == baseline, "the embedded worker changed the baseline")
        # A volume still on positional IDs cannot be pinned: refused by name.
        legacy = root / "legacy.raw"
        legacy.write_bytes(build_image(192, {"/work/bin/launch.elf": program}))
        with boot(args, code, variables, root / "legacy", legacy, sector, label + "-legacy") as s:
            refused(s, "run /work/bin/launch.elf", b"identity-unavailable")
        if args.fixtures:
            first_touch_oom(args, code, variables, root / "demand-oom", disk, sector, label)
        # (e) the same program runs again after a cold reboot.
        with boot(args, code, variables, root / "cold", disk, sector, label + "-cold") as s:
            baseline = frame_totals(s)
            require(b"EIDOLON_LAUNCH_RECEIPTS none" in s.command("launch receipts", TOP),
                    "a receipt survived a cold reboot")
            ended(s, "run --grant clock /work/bin/launch-safe.elf again", 2, "exit",
                  (b"LAUNCH ARGS 2 /work/bin/launch-safe.elf again", b"LAUNCH CLOCK OK"))
            require(frame_totals(s) == baseline, "a cold launch leaked worker frames")
            refused(s, "run /work/bin/truncated.elf", b"unsupported-layout")
            require(frame_totals(s) == baseline, "a cold refusal took frames")
            if write_at_receipt is not None:
                s.command(f"receipt {WRITE_AT_ID}", TOP, write_at_receipt)
                s.command(f"receipt {BOUNDARY_ID}", TOP, boundary_receipt)
                ended(s, f"run --grant file:{WRITE_AT_PATH} /work/bin/launch-safe.elf", 1, "exit",
                      (b"LAUNCH FILE prefix:XY:suffix. EOF\r\n",))
                require(frame_totals(s) == baseline, "a cold write-at read leaked frames")
        if write_at_receipt is not None:
            check_published_bytes(disk, root / "partial-export", WRITE_AT_PATH, WRITE_AT_COMMITTED)
            check_published_bytes(disk, root / "boundary-export", BOUNDARY_PATH, BOUNDARY_COMMITTED)
            print(f"Q35 native write-at {sector}: discard, receipt replay, cold receipt and exact bytes PASS",
                  flush=True)
            print(f"Q35 native write-at identity {sector}: exact replay accepted, changed offset refused PASS",
                  flush=True)
            print(f"Q35 native write-at abort {sector}: fault and timeout leave no draft or disk changes PASS",
                  flush=True)
            print(f"Q35 native write-at boundary {sector}: cold receipt and exact bytes across two blocks PASS",
                  flush=True)
        print(f"Q35 {args.smp} vCPU stored launch {args.image} {sector}: pinned file, arguments, budgets and capability "
              "handles, directory and write grants, refusal reasons and full frame return PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--smp", type=int, default=1, choices=(1, 2, 4))
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--image", default="guest-native-launch",
                   help="guest-native-launch (with fault fixtures) or guest-native-source")
    p.add_argument("--replay", action="store_true",
                   help="record every case that ends and replay it exactly (the R3 gate)")
    args = p.parse_args()
    global GATE
    GATE = Gate() if args.replay else None
    args.selector = args.image
    args.fixtures = args.image == "guest-native-launch"
    args.cpu = "max"
    elf = args.build_dir / "guest/launch-user.elf"
    require(image_load_pages(elf) <= 1024, "the launch fixture does not fit the image allowance")
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for task in [pool.submit(exercise, args, code, variables, w) for w in (512, 4096)]:
            task.result()
    if GATE:
        GATE.report(f"{args.image} at {args.smp} vCPU{'s' if args.smp > 1 else ''}")


if __name__ == "__main__":
    main()
