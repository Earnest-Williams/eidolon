#!/usr/bin/env python3
"""Start a program stored in EidolonFS under the explicit start-up contract."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import tempfile

from check_boot import firmware
from check_guest_native_source import frame_totals, image_load_pages
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROGRAM = b"native> "


def ended(s, command, status, reason, expected=()):
    """Run one controller command and read its end line, not just its start."""
    out = s.command(command, TOP)
    require(b"EIDOLON_LAUNCH_END" in out, f"{command}: no end line in {out!r}")
    require(f"status={status} reason={reason}".encode() in out,
            f"{command}: expected status={status} reason={reason} in {out!r}")
    require(b"EIDOLON_GUEST_DRAFT_READY" not in out, f"{command}: a launch left a draft")
    for marker in expected:
        require(marker in out, f"{command}: {marker!r} not in {out!r}")
    return out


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
            "/work/bin/truncated.elf": program[:64],
            "/work/bin/malformed.elf": b"not an ELF at all" * 8,
            "/work/data.txt": b"granted bytes\n",
            "/system/private": b"not guest readable",
        }
        disk.write_bytes(build_image(192, payloads, stable_ids=True))
        label = f"m107-{args.image}-{sector}"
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
            refused(s, "run --memory 41943041 /work/bin/launch.elf", b"over-budget")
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
                s.command("launch-cut-read", TOP, b"EIDOLON_LAUNCH_FIXTURE armed segment read failure")
                ended(s, "run /work/bin/launch-safe.elf", 0, "storage-error")
                require(frame_totals(s) == baseline, "partial segment read leaked worker frames")
                ended(s, "run /work/bin/launch-safe.elf recovery", 2, "exit")
                require(frame_totals(s) == baseline, "post-I/O recovery launch leaked frames")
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
            s.command("run --grant input --memory 8192 /work/bin/launch-safe.elf input-oom", b"eid-c> ")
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
        print(f"Q35 {args.smp} vCPU stored launch {args.image} {sector}: pinned file, arguments, budgets and capability "
              "handles, refusal reasons and full frame return PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--smp", type=int, default=1, choices=(1, 2, 4))
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--image", default="guest-native-launch",
                   help="guest-native-launch (with fault fixtures) or guest-native-source")
    args = p.parse_args()
    args.selector = args.image
    args.fixtures = args.image == "guest-native-launch"
    args.cpu = "max"
    elf = args.build_dir / "guest/launch-user.elf"
    require(image_load_pages(elf) <= 1024, "the launch fixture does not fit the image allowance")
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for task in [pool.submit(exercise, args, code, variables, w) for w in (512, 4096)]:
            task.result()


if __name__ == "__main__":
    main()
