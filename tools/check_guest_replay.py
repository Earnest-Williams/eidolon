#!/usr/bin/env python3
"""Replay R2: replay one thread (docs/native-replay.md).

On the SMP-probe kernel at two virtual CPUs, each case records a launch
and replays it:
- the replay-calls fixture, a counter reader, an unassigned call and a
  faulting instruction replay to the recorded end, with every call's
  registers and mailbox matching; replay prompts nobody and leaves the
  volume's generation unchanged;
- comparison mode: an image with one call changed diverges at that call,
  by name; the same program laid out at other addresses matches;
- a map the original was refused is refused in replay although the replay
  has memory to spare, and a replay given too little memory reports its
  environment, not a divergence;
- a run of more calls than one request window replays to its end.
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
from check_guest_record import PROGRAM, RECORDING, fixture_run, run
from mkefs import build_image

CHANGED = "/work/bin/changed.elf"
RELAID = "/work/bin/relaid.elf"
END = re.compile(rb"EIDOLON_REPLAY_END recording=(\d+) mode=(exact|compare) entries=(\d+) "
                 rb"result=(matched|diverged|environment)")


def slow_wait(s, marker: bytes, seconds: float) -> None:
    """Serial.wait gives up after 25 s; long runs take longer."""
    until = time.monotonic() + seconds
    while True:
        try:
            s.wait(marker)
            return
        except RuntimeError:
            if time.monotonic() > until:
                raise


def recorded(out: bytes) -> tuple:
    m = RECORDING.search(out)
    require(m is not None, f"no recording {out[-1500:]!r}")
    return int(m.group(1)), int(m.group(3))


def replay(s, args: str) -> tuple:
    at = len(s.log)
    s.command(f"replay {args}", TOP)
    if not END.search(bytes(s.log[at:])):
        slow_wait(s, b"EIDOLON_REPLAY_END", 600)
    # The launch's own end follows the replay's report.
    if b"EIDOLON_LAUNCH_END" not in s.log[s.log.rfind(b"EIDOLON_REPLAY_END"):] and \
            b"EIDOLON_LAUNCH_REFUSED" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_END")
    last = max(s.log.rfind(b"EIDOLON_LAUNCH_END"), s.log.rfind(b"EIDOLON_LAUNCH_REFUSED"))
    if b"\n" not in s.log[last:]:
        s.wait(b"\n")
    out = bytes(s.log[at:])
    m = END.search(out)
    require(m is not None, f"replay {args}: {out[-2000:]!r}")
    return m, out


def generation(out: bytes) -> bytes:
    m = re.search(rb"EIDOLON_LAUNCH_BEGIN .*? generation=([0-9a-f]+)", out)
    require(m is not None, f"no launch begin {out[-1500:]!r}")
    return m.group(1)


def exact(s, ident: int, entries: int, what: str) -> bytes:
    m, out = replay(s, str(ident))
    require(m.group(4) == b"matched" and m.group(2) == b"exact", f"{what}: {out[-2500:]!r}")
    require(int(m.group(3)) == entries, f"{what}: replayed {m.group(3)} of {entries} entries")
    require(b"EIDOLON_JOB_INPUT line requested" not in out and b"DRAFT_READY" not in out,
            f"{what}: the replay asked for something {out!r}")
    require(b"EIDOLON_RECORDING " not in out, f"{what}: the replay was recorded")
    return out


def check_exact(s) -> int:
    out = fixture_run(s, True)
    fixture, entries = recorded(out)
    before = generation(out)
    replayed = exact(s, fixture, entries, "replay-calls")
    require(generation(replayed) == before, "the volume changed between recording and replay")
    for mode, grants, marker in (("counter", "", b"LAUNCH COUNTER"), ("unassigned", "", None),
                                 ("rdpmc", "", None), ("page-fault", "", None),
                                 ("local-calls", "--ap 1 --grant clock ", b"LAUNCH LOCAL FAST CALLS OK")):
        out = run(s, f"run --record {grants}{PROGRAM} {mode}", *([marker] if marker else []))
        ident, n = recorded(out)
        if mode == "page-fault":
            require(b"fault=0e" in out and b"cr2=0000000000005000" in out, out)
        exact(s, ident, n, mode)
    after = run(s, f"run {PROGRAM} counter", b"LAUNCH COUNTER")
    require(generation(after) == before, "replay changed the volume")
    print(f"R2 replay: replay-calls ({entries} entries), a counter reader, an unassigned call, a faulting "
          f"rdpmc, a page fault at 0x5000 and 40 calls answered on an application "
          f"processor each replay to the recorded end, registers and address included; nothing asked, "
          f"nothing written PASS", flush=True)
    return fixture


def check_compare(s, fixture: int) -> None:
    m, out = replay(s, f"--image {CHANGED} {fixture}")
    d = re.search(rb"EIDOLON_REPLAY_DIVERGED entry=(\d+) stamp=\d+ what=operation expected=(\S+) got=(\S+)", out)
    require(m.group(4) == b"diverged" and d is not None and d.group(2) == b"clock" and d.group(3) == b"random",
            f"the changed image: {out[-2500:]!r}")
    m, out = replay(s, f"--image {RELAID} {fixture}")
    require(m.group(4) == b"matched" and m.group(2) == b"compare", f"the relaid image: {out[-2500:]!r}")
    print(f"R2 replay: the changed image diverges at entry {d.group(1).decode()} (expected clock, got random); "
          f"the image laid out at other addresses matches in comparison mode PASS", flush=True)


def check_memory(s) -> None:
    out = run(s, f"run --record --memory 8388608 {PROGRAM} map-replay", b"LAUNCH MAP REPLAY OK")
    ident, n = recorded(out)
    # The replay's own budget is the largest launch memory, so the 16 MiB
    # map would succeed if it were tried: refused all the same.
    exact(s, ident, n, "map-replay")
    m, out = replay(s, f"--memory 1048576 {ident}")
    require(m.group(4) == b"environment" and b"EIDOLON_REPLAY_ENVIRONMENT" in out and
            b"EIDOLON_REPLAY_DIVERGED" not in out, f"short replay: {out[-2500:]!r}")
    print("R2 replay: the map refused over budget is refused in a replay with memory to spare; a replay "
          "with 1 MiB, short of the 2 MiB the original mapped, reports its environment PASS", flush=True)


def check_long(s) -> None:
    # A resident launch is not held to the request window; a replay is
    # not either, because it renews the window at every call (F7).
    s.command("set replay.log_bytes 4194304", TOP, b"\n")
    at = len(s.log)
    s.command(f"start --resident --record --cpu-ms 50 --grant clock --memory 2097152 {PROGRAM} long-loop", TOP)
    for marker in (b"LAUNCH LONG LOOP DONE", b"EIDOLON_RECORDING id="):
        if marker not in s.log[at:]:
            slow_wait(s, marker, 600)
    if b"EIDOLON_LAUNCH_END" not in s.log[s.log.rfind(b"EIDOLON_RECORDING id="):]:
        s.wait(b"EIDOLON_LAUNCH_END")
    s.wait(b"\n")
    ident, n = recorded(bytes(s.log[at:]))
    require(n > 16384, f"only {n} entries")
    exact(s, ident, n, "long-loop")
    s.command("set replay.log_bytes 65536", TOP, b"\n")
    out = run(s, f"run --record --grant clock {PROGRAM} call-loop", b"LAUNCH CALL LOOP DONE")
    partial, _ = recorded(out)
    m, out = replay(s, str(partial))
    require(m.group(4) == b"environment" and b"reason=log-partial" in out, f"partial log: {out[-2000:]!r}")
    s.command("replay 999", TOP, b"no-such-recording")
    s.command("unset replay.log_bytes", TOP, b"\n")
    print("R2 replay: a partial log replays to its mark and reports the log, not a divergence; an "
          "unknown recording is refused PASS", flush=True)
    print(f"R2 replay: a run of {n} calls, more than one request window, replays to its end PASS", flush=True)


def check_staged(args, code, variables) -> None:
    """A staged write, on the kernel where a foreground launch may write:
    its bytes are checked by the mailbox digests, and the replay stages
    nothing and publishes nothing."""
    args = argparse.Namespace(**{**vars(args), "smp": 1, "image": "guest-native-source",
                                 "selector": "guest-native-source"})
    files = {PROGRAM: (args.build_dir / "guest/launch-user.elf").read_bytes(), "/work/out.txt": b"original.\n"}
    with tempfile.TemporaryDirectory(prefix="eidolon-r2w-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, files, stable_ids=True))
        with boot(args, code, variables, root / "vm", disk, 512, "r2-replay-write") as s:
            out = run(s, f"run --record --grant file:/work/out.txt,write:/work/out.txt {PROGRAM} write-replace",
                      b"LAUNCH WRITE STAGED REPLACED")
            require(b"EIDOLON_GUEST_DRAFT_READY" in out, out)
            ident, n = recorded(out)
            # Publish the edit: the file the program read (and replaced)
            # is now different, and the replay must not notice.
            committed = s.command("commit", TOP)
            require(b"EIDOLON_GUEST_PUBLISHED generation=" in committed, committed)
            out = exact(s, ident, n, "write-replace")
            require(b"DRAFT_READY" not in out and b"EIDOLON_GUEST_EXIT no sealed draft" in out, out)
            require(generation(out) != b"0001", "the commit did not change the volume")
    print("R2 replay: a launch that read a file and staged a write replays to its end after that file "
          "changed, with the same offered bytes, and the replay stages nothing PASS", flush=True)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    args = argparse.Namespace(**vars(args), cpu="max", smp=2, memory=512, image="guest-native-smp-probe",
                              selector="guest-native-smp-probe", fixtures=False)
    files = {PROGRAM: (args.build_dir / "guest/launch-user.elf").read_bytes(),
             CHANGED: (args.build_dir / "guest/launch-changed.elf").read_bytes(),
             RELAID: (args.build_dir / "guest/launch-relaid.elf").read_bytes()}
    with tempfile.TemporaryDirectory(prefix="eidolon-r2-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, files, stable_ids=True))
        with boot(args, code, variables, root / "vm", disk, 512, "r2-replay") as s:
            fixture = check_exact(s)
            check_compare(s, fixture)
            check_memory(s)
            check_long(s)
    check_staged(args, code, variables)


if __name__ == "__main__":
    main()
