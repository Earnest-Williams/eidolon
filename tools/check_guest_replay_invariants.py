#!/usr/bin/env python3
"""Replay R0: the invariant checker (docs/native-replay.md).

The guest-native-replay-check kernel compares, around every call, every
register but %rax, the vector state, the selectors and FS base, and a
digest of the user pages outside the mailbox. This gate:
- plants each kind of kernel bug the checker is for (a register, a user
  byte, the vector state) and requires it to be reported;
- runs a fixture that makes each kind of call, including the four
  completions that happen later (a line and a key delivered to a job, a
  key wait that expires, a child that ends), and requires every check to
  pass and each later completion to have been checked;
- reads a directory grant and starts a thread;
- runs the application processor's fast path with two virtual CPUs.
"""
import argparse
import os
from pathlib import Path
import re
import tempfile
import time

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROGRAM = "/work/bin/probe.elf"
CHECKED = re.compile(rb"EIDOLON_REPLAY_CHECKED calls=(\d+) broken=(\d+) ap=(\d+) pages=(\d+) "
                     rb"line=(\d+) key=(\d+) key-expired=(\d+) child=(\d+) ops=([0-9a-f]{64})")
# Every call this kernel answers and resumes after. GU_EXIT and
# GU_THREAD_EXIT never resume; GU_CAP_WRITE needs a foreground launch,
# which this kernel does not offer; health checks, pasted lines and the
# model, tool, conversation and handoff calls live in other kernels.
CALLS = {1: "service", 2: "line", 3: "output", 5: "budget", 8: "clock", 9: "random", 10: "key",
         11: "cap-read", 12: "publish", 13: "spawn", 14: "child-wait", 15: "child-end",
         16: "child-close", 17: "map-required", 18: "thread-start", 20: "dir-entry",
         21: "dir-open", 22: "cap-close", 30: "job-start", 32: "vm-query", 33: "vm-map",
         34: "vm-unmap", 42: "model-available"}
FIELDS = ("calls", "broken", "ap", "pages", "line", "key", "key_expired", "child")


def counts(log):
    """The kernel's running totals, as of the last launch that ended."""
    found = CHECKED.findall(bytes(log))
    if not found:
        return dict.fromkeys(FIELDS + ("ops",), 0)
    last = found[-1]
    out = {k: int(v) for k, v in zip(FIELDS, last[:8])}
    out["ops"] = int(last[8], 16)
    return out


def ended(s):
    s.wait(b"EIDOLON_LAUNCH_END")
    s.wait(b"\n")


def run(s, command, *markers):
    at = len(s.log)
    s.command(command, TOP)
    for marker in markers:
        if marker not in s.log[at:]:
            s.wait(marker)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        ended(s)
    return bytes(s.log[at:])


def planted(s, mode, changed):
    """A kernel bug on purpose: the checker must name what changed."""
    before = counts(s.log)["broken"]
    out = run(s, f"run {PROGRAM} {mode}")
    require(f"EIDOLON_REPLAY_BROKEN op=250 changed={changed}".encode() in out,
            f"{mode}: not reported {out!r}")
    after = counts(s.log)["broken"]
    require(after > before, f"{mode}: broken count {before} -> {after}")
    print(f"R0 replay check: a planted change of {changed} is reported", flush=True)
    return after


def fixture(s):
    before = counts(s.log)
    at = len(s.log)
    s.command(f"run --grant clock,random,input,spawn,file:{PROGRAM} --memory 8388608 "
              f"--time 30000 {PROGRAM} replay-calls force-storage", TOP)
    out = bytes(s.log[at:])
    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
    require(job is not None, f"the fixture is not a job: {out!r}")
    ident = job.group(1).decode()
    if b"EIDOLON_JOB_INPUT line requested" not in s.log[at:]:
        s.wait(b"EIDOLON_JOB_INPUT line requested")
    s.command(f"input {ident} replayed", TOP, b"EIDOLON_JOB_INPUT accepted")
    if b"REPLAY LINE replayed" not in s.log[at:]:
        s.wait(b"REPLAY LINE replayed")
    # The key must find the program waiting, so that its delivery is a
    # later completion and not a queued key read at once.
    time.sleep(2)
    s.command(f"key {ident} 65 a", TOP, b"EIDOLON_JOB_INPUT accepted")
    for marker in (b"REPLAY KEY 65", b"REPLAY KEY EXPIRED", b"REPLAY CHILD TIMEOUT", b"REPLAY CALLS DONE"):
        if marker not in s.log[at:]:
            s.wait(marker)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        ended(s)
    log = bytes(s.log[at:])
    require(b"EIDOLON_REPLAY_BROKEN" not in log, f"the fixture broke an invariant {log!r}")
    require(b"EIDOLON_LAUNCH_END status=" in log and b"reason=exit" in log, f"fixture end {log!r}")
    after = counts(s.log)
    for kind in ("line", "key", "key_expired", "child"):
        require(after[kind] > before[kind], f"no {kind} completion was checked: {after}")
    require(after["pages"] > before["pages"], f"no page was compared: {after}")
    return after


def directory_and_thread(s):
    """A directory grant's calls, and a thread (which pauses the page check
    for its sandbox: another thread may write memory before a caller
    resumes). This kernel runs every launch as a job, so a write grant,
    which needs the controller's foreground sandbox, is refused here."""
    out = run(s, f"run --grant dir:/work/d {PROGRAM}", b"LAUNCH DIR")
    out += run(s, f"run --grant threads --memory 8388608 {PROGRAM} thread-number", b"LAUNCH THREAD NUMBER")
    require(b"EIDOLON_REPLAY_BROKEN" not in out, f"a launch broke an invariant {out!r}")


def profile(args, code, variables, smp):
    args = argparse.Namespace(**vars(args), cpu="max", smp=smp, image="guest-native-replay-check",
                              selector="guest-native-replay-check", fixtures=False)
    program = (args.build_dir / "guest/launch-user.elf").read_bytes()
    with tempfile.TemporaryDirectory(prefix="eidolon-r0-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, {PROGRAM: program, "/work/d/a.txt": b"replay a\n",
                                            "/work/d/sub/b.txt": b"replay b\n"}, stable_ids=True))
        with boot(args, code, variables, root / "vm", disk, 512, f"r0-replay-check-{smp}") as s:
            broken = 0
            for mode, changed in (("replay-break-register", "rbx"),
                                  ("replay-break-memory", "user-memory"),
                                  ("replay-break-vector", "vector-state")):
                broken = planted(s, mode, changed)
            fixture(s)
            directory_and_thread(s)
            result = counts(s.log)
            require(result["broken"] == broken, f"the fixture broke an invariant: {result}")
            if smp > 1:
                ap = result["ap"]
                out = run(s, f"run --ap 1 --grant clock {PROGRAM} local-calls", b"LAUNCH LOCAL FAST CALLS OK")
                require(b"EIDOLON_REPLAY_BROKEN" not in out, f"the fast path broke an invariant {out!r}")
                result = counts(s.log)
                require(result["ap"] >= ap + 40, f"fast-path calls not checked: {ap} -> {result['ap']}")
            ops = [n for n in range(256) if result["ops"] >> n & 1]
            missing = [CALLS[n] for n in CALLS if n not in ops]
            require(not missing, f"calls never checked: {missing}")
            print(f"R0 replay check smp={smp}: {result['calls']} calls checked "
                  f"({result['ap']} on an application processor), {result['pages']} page comparisons, "
                  f"later completions line={result['line']} key={result['key']} "
                  f"key-expired={result['key_expired']} child={result['child']}; "
                  f"all {len(CALLS)} resuming calls checked PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    base = argparse.Namespace(machine=args.machine, build_dir=args.build_dir, qemu=args.qemu, memory=512)
    for smp in (1, 2):
        profile(base, code, variables, smp)


if __name__ == "__main__":
    main()
