#!/usr/bin/env python3
"""Replay R1: recording one launch (docs/native-replay.md).

On the SMP-probe kernel at two virtual CPUs this checks:
- a recorded run of the replay-calls fixture shows the program exactly
  what an unrecorded run does (rule 1);
- its log, decoded by tools/replay_log.py from the format description,
  holds the calls the fixture makes in the order this test expects from
  reading the fixture, with the four later completions, and every
  presented and resulting mailbox rebuilds from the log;
- counter reads are entries of their own; a call number nothing answers
  is recorded unchanged; calls answered on an application processor are
  recorded in order;
- logs live in the pool's recording account, never the program's;
- a log at replay.log_bytes is marked partial while the run carries on;
- --record, --no-record, replay.record and its lock combine as specified.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import tempfile
import time

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image
import replay_log

PROGRAM = "/work/bin/probe.elf"
GRANTS = f"clock,random,input,spawn,file:{PROGRAM}"
OPS = {1: "service", 2: "line", 3: "output", 5: "budget", 8: "clock", 9: "random", 10: "key",
       11: "cap-read", 12: "publish", 13: "spawn", 14: "child-wait", 15: "child-end",
       16: "child-close", 17: "map-required", 30: "job-start", 32: "vm-query", 33: "vm-map",
       34: "vm-unmap", 42: "model-available", 200: "unassigned"}
RECORDING = re.compile(rb"EIDOLON_RECORDING id=(\d+) receipt=(\d+) entries=(\d+) bytes=(\d+) "
                       rb"frames=(\d+) partial=([01]) sha256=([0-9a-f]{64})")


def expected_calls() -> list:
    """The fixture's calls apart from output, written from reading
    guest/native_launch.c: the start-up probe, replay_calls, force-storage,
    then probe_memory. '+' marks a call that may repeat."""
    prelude = ["clock", "random", "cap-read", "cap-read"]
    fixture = ["vm-map", "clock", "clock", "random", "vm-map", "vm-query", "vm-unmap", "line",
               "key", "key", "key", "key",
               "spawn", "child-wait+", "child-close",
               "spawn", "child-end", "child-wait+", "child-close",
               "map-required", "budget", "publish", "model-available", "job-start"]
    # probe_memory's first map is refused: replay_calls left that page
    # mapped, so it makes no second map and no unmap.
    return prelude + fixture + ["service+", "vm-map"]


def matches(names: list, pattern: list) -> bool:
    i = 0
    for want in pattern:
        name = want.rstrip("+")
        if i >= len(names) or names[i] != name:
            return False
        i += 1
        while want.endswith("+") and i < len(names) and names[i] == name:
            i += 1
    return i == len(names)


def finished(s, at: int) -> bytes:
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_END")
    if not s.log[at:].rstrip().endswith(b"\n") and b"\n" not in s.log[s.log.rfind(b"EIDOLON_LAUNCH_END"):]:
        s.wait(b"\n")
    return bytes(s.log[at:])


def run(s, command: str, *markers: bytes) -> bytes:
    at = len(s.log)
    s.command(command, TOP)
    for marker in markers:
        if marker not in s.log[at:]:
            s.wait(marker)
    return finished(s, at)


def fetch(s, out: bytes) -> tuple:
    """The sealed log a launch reported, as decoded bytes."""
    m = RECORDING.search(out)
    require(m is not None, f"no recording reported {out[-2000:]!r}")
    ident = int(m.group(1))
    at = len(s.log)
    s.command(f"recording {ident}", TOP, b"EIDOLON_RECORDING_DATA_END id=%d" % ident)
    if b"\n" not in s.log[s.log.rfind(b"EIDOLON_RECORDING_DATA_END"):]:
        s.wait(b"\n")
    text = bytes(s.log[at:])
    data = bytes.fromhex("".join(x.decode() for x in re.findall(rb"EIDOLON_RECORDING_DATA ([0-9a-f]+)", text)))
    require(len(data) == int(m.group(4)), f"log length {len(data)} != {m.group(4)}")
    require(hashlib.sha256(data).hexdigest() == m.group(7).decode(), "log digest")
    return m, replay_log.decode(data)


def fixture_run(s, record: bool) -> bytes:
    at = len(s.log)
    flag = "--record " if record else ""
    s.command(f"run {flag}--grant {GRANTS} --memory 8388608 --time 30000 {PROGRAM} replay-calls force-storage", TOP)
    out = bytes(s.log[at:])
    job = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
    require(job is not None, f"the fixture is not a job: {out!r}")
    ident = job.group(1).decode()
    if b"EIDOLON_JOB_INPUT line requested" not in s.log[at:]:
        s.wait(b"EIDOLON_JOB_INPUT line requested")
    s.command(f"input {ident} replayed", TOP, b"EIDOLON_JOB_INPUT accepted")
    if b"REPLAY LINE replayed" not in s.log[at:]:
        s.wait(b"REPLAY LINE replayed")
    time.sleep(2)  # the key must find the program waiting
    s.command(f"key {ident} 65 a", TOP, b"EIDOLON_JOB_INPUT accepted")
    for marker in (b"REPLAY KEY 65", b"REPLAY CALLS DONE", b"LAUNCH FORCE STORAGE DENIED"):
        if marker not in s.log[at:]:
            s.wait(marker)
    return finished(s, at)


def program_lines(out: bytes) -> list:
    return [line for line in out.split(b"\n") if line.lstrip().startswith((b"REPLAY ", b"LAUNCH "))]


def check_fixture(s, program: bytes) -> None:
    plain = fixture_run(s, False)
    require(b"EIDOLON_RECORDING" not in plain, "an unrecorded launch was recorded")
    out = fixture_run(s, True)
    require(program_lines(out) == program_lines(plain),
            f"recording changed what the program saw:\n{program_lines(plain)}\n{program_lines(out)}")
    m, log = fetch(s, out)
    h = log.header
    require(h.argv == [PROGRAM, "replay-calls", "force-storage"], f"argv {h.argv}")
    require(h.image_sha256 == hashlib.sha256(program).digest(), "image digest")
    require(h.revision and h.memory_bytes == 8388608 and h.time_ms == 30000, f"header {h}")
    contract = re.search(rb"EIDOLON_MACHINE_CONTRACT cr0=([0-9a-f]+) cr4=([0-9a-f]+) xcr0=([0-9a-f]+) "
                         rb"efer=([0-9a-f]+)", bytes(s.log))
    require((h.cr0, h.cr4, h.xcr0, h.efer) == tuple(int(x, 16) for x in contract.groups()), "contract")
    require(log.partial_at is None and log.end.reason == "exit" and log.end.open_call is not None and
            log.end.open_call.op == 4, f"end {log.end.reason} {log.end.open_call}")
    require(len(log.entries) == int(m.group(3)), "entry count")
    stamps = [e.stamp for e in log.entries]
    require(stamps == sorted(stamps) and len(set(stamps)) == len(stamps), "stamps out of order")
    calls = [e for e in log.entries if e.kind == replay_log.KIND_CALL]
    names = [OPS.get(e.op, str(e.op)) for e in calls if e.op != 3]
    require(matches(names, expected_calls()), f"calls {names}")
    for e in calls:
        require(set(e.changed) <= {"rax"}, f"call {e.op} changed {sorted(e.changed)}")
    # ei_request: op and n (u32 each), offset (u64), a 72-byte path, then
    # the bytes: the program's output is n bytes at offset 88.
    blob = b""
    for e, before, after in replay_log.mailboxes(log):
        if e.op == 3:
            n = int.from_bytes(before[4:8], "little")
            blob += before[88:88 + n]
        if e.op == 2:
            require(after[88:96] == b"replayed", "the line is not in the log")
    for line in (b"REPLAY LINE replayed", b"REPLAY KEY 65", b"REPLAY CALLS DONE", b"LAUNCH ARGS 3 /work/bin/probe.elf"):
        require(line in blob, f"output {line!r} is not in the log")
    print(f"R1 record: replay-calls recorded as {len(log.entries)} entries, {m.group(4).decode()} bytes in "
          f"{m.group(5).decode()} frames; the program saw the same as unrecorded; "
          f"{len(names)} non-output calls in the expected order; every mailbox rebuilds PASS", flush=True)


def check_small(s) -> None:
    out = run(s, f"run --record {PROGRAM} counter", b"LAUNCH COUNTER")
    _, log = fetch(s, out)
    reads = [e for e in log.entries if e.kind == replay_log.KIND_COUNTER]
    require(len(reads) >= 4 and all(e.op in (0x0f31, 0x0f01f9) for e in reads), f"counter reads {reads}")
    for e in reads:
        # rdx and rcx appear only where their value changed.
        require({"rax", "rip"} <= set(e.changed) <= {"rax", "rdx", "rcx", "rip"}, f"counter {e.changed}")
    require([e.changed["rax"] for e in reads] == list(range(1, len(reads) + 1)), "counter values")
    # A call number nothing answers ends the launch (bad-call), so it is
    # the end's open call, recorded like any other.
    out = run(s, f"run --record {PROGRAM} unassigned")
    require(b"detail=bad-call" in out and b"LAUNCH UNASSIGNED" not in out, out)
    _, log = fetch(s, out)
    odd = log.end.open_call
    require(odd is not None and odd.op == 200 and odd.args == (1, 2, 3) and
            (log.end.reason, log.end.detail) == ("fault", "bad-call"), f"unassigned {log.end}")
    list(replay_log.mailboxes(log))
    out = run(s, f"run --record --ap 1 --grant clock {PROGRAM} local-calls", b"LAUNCH LOCAL FAST CALLS OK")
    _, log = fetch(s, out)
    fast = re.search(rb"ap-local-calls=(\d+)", out)
    require(fast is not None and int(fast.group(1)) > 0, f"no call answered on the AP {out!r}")
    # The fixture's loop: 20 times a clock read then a query, each answered
    # on the application processor, in that order.
    loop = [e.op for e in log.entries if e.kind == replay_log.KIND_CALL and e.op in (8, 32)][-40:]
    require(log.header.ap_slot == 1 and loop == [8, 32] * 20, f"AP calls {loop}")
    print(f"R1 record: {len(reads)} counter reads, an unassigned call, 40 calls answered on an "
          f"application processor ({int(fast.group(1))} on its fast path), each in order PASS", flush=True)


def check_account(s) -> None:
    at = len(s.log)
    s.command("recordings", TOP, b"\n")
    time.sleep(0.5)
    listed = RECORDING.findall(bytes(s.log[at:]))
    frames = sum(int(x[4]) for x in listed)
    at = len(s.log)
    s.command("memory", TOP, b"frames total=")
    time.sleep(0.5)
    text = bytes(s.log[at:])
    m = re.search(rb"owner 0000000000000003 recordings owned=(\d+)", text)
    require(m is not None and int(m.group(1)) == frames, f"recording account {m and m.group(0)} vs {frames} {text!r}")
    at = len(s.log)
    s.command("launch receipts", TOP, b"EIDOLON_LAUNCH_RECEIPT")
    time.sleep(0.5)
    receipts = dict(re.findall(rb"EIDOLON_LAUNCH_RECEIPT serial=(\d+) .*? recording=(\d+)", bytes(s.log[at:])))
    for x in listed:
        require(receipts.get(x[1]) == x[0], f"receipt {x[1]} does not name recording {x[0]}: {receipts}")
    print(f"R1 record: {len(listed)} kept logs hold {frames} frames, all in the recording account; each "
          f"launch receipt names its recording PASS", flush=True)


def check_partial(s) -> None:
    s.command("set replay.log_bytes 65536", TOP, b"\n")
    out = run(s, f"run --record --grant clock {PROGRAM} call-loop", b"LAUNCH CALL LOOP DONE")
    m, log = fetch(s, out)
    require(m.group(6) == b"1" and log.partial_at is not None and log.end.reason == "exit", f"partial {m.group(0)}")
    require(int(m.group(4)) <= 65536, "log over its limit")
    plain = run(s, f"run --grant clock {PROGRAM} call-loop", b"LAUNCH CALL LOOP DONE")
    require(program_lines(plain) == program_lines(out), "a partial log changed what the program saw")
    s.command("unset replay.log_bytes", TOP, b"\n")
    print(f"R1 record: a 64 KiB log is marked partial after {log.partial_at[1]} entries and the run "
          f"carries on unchanged PASS", flush=True)


def refused(s, command: str, reason: bytes) -> None:
    at = len(s.log)
    s.command(command, TOP)
    if b"EIDOLON_LAUNCH_REFUSED" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_REFUSED")
    if b"\n" not in s.log[s.log.rfind(b"EIDOLON_LAUNCH_REFUSED"):]:
        s.wait(b"\n")
    require(b"EIDOLON_LAUNCH_REFUSED reason=" + reason in s.log[at:], f"{command}: {s.log[at:]!r}")


def check_switches(s) -> None:
    refused(s, f"run --record --no-record {PROGRAM}", b"invalid-option")
    s.command("set replay.record on", TOP, b"\n")
    out = run(s, f"run {PROGRAM}")
    require(RECORDING.search(out), "replay.record on did not record")
    out = run(s, f"run --no-record {PROGRAM}")
    require(not RECORDING.search(out), "--no-record recorded")
    s.command("set replay.record off", TOP, b"\n")
    s.command("set replay.record_locked on", TOP, b"\n")
    refused(s, f"run --record {PROGRAM}", b"recording-locked")
    s.command("unset replay.record_locked", TOP, b"\n")
    s.command("unset replay.record", TOP, b"\n")
    print("R1 record: --no-record wins, the setting records, the lock refuses --record against it PASS",
          flush=True)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    args = argparse.Namespace(**vars(args), cpu="max", smp=2, memory=512, image="guest-native-smp-probe",
                              selector="guest-native-smp-probe", fixtures=False)
    program = (args.build_dir / "guest/launch-user.elf").read_bytes()
    with tempfile.TemporaryDirectory(prefix="eidolon-r1-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, {PROGRAM: program}, stable_ids=True))
        with boot(args, code, variables, root / "vm", disk, 512, "r1-record") as s:
            check_fixture(s, program)
            check_small(s)
            check_account(s)
            check_partial(s)
            check_switches(s)


if __name__ == "__main__":
    main()
