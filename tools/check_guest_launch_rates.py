#!/usr/bin/env python3
"""A launch's request and output budgets are rates, not totals.

Each 100 ms accounting period renews a non-resident launch's call window
(launch.calls_per_period) and output share (launch.output_per_period). A
launch that has used a period's share waits for the next one; it is not
ended. Its time budget bounds the whole run.

On the SMP-probe kernel, where every launch is a background job, and on
the source kernel, where launches run in the foreground:
- a launch with no input makes more calls than one window (18,000 clock
  reads) and ends with exit;
- a launch with no input writes 100 KiB, more than one share, and none of
  it is refused;
- with the rates turned down, both still finish, the launch end reports
  how often the launch waited (throttled=N), and the time taken is at
  least what the rate allows;
- a launch waiting for a period still ends at its deadline, and `end ID`
  ends a waiting job;
- a launch with no input computes until its deadline: a foreground
  launch's CPU slice is renewed, not ended, while time remains.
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
from check_guest_record import PROGRAM, finished
from check_guest_replay import slow_wait
from mkefs import build_image

END = re.compile(rb"EIDOLON_LAUNCH_END status=(\d+) reason=([a-z-]+)(?: detail=([a-z-]+))?[^\n]*")
THROTTLED = re.compile(rb" throttled=(\d+)")


def launch(s, command: str, marker: bytes, seconds: float = 120) -> tuple:
    at = len(s.log)
    began = time.monotonic()
    s.command(command, TOP)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        slow_wait(s, b"EIDOLON_LAUNCH_END", seconds)
    out = finished(s, at)
    took = time.monotonic() - began
    m = END.search(out)
    require(m is not None, f"{command}: no launch end {out[-1500:]!r}")
    require(m.group(2) == b"exit" and m.group(1) == b"2" and marker in out,
            f"{command}: {m.group(0)!r} {out[-1500:]!r}")
    t = THROTTLED.search(m.group(0))
    return out, (int(t.group(1)) if t else 0), took


def check(s, where: str) -> None:
    out, waits, _ = launch(s, f"run --time 60000 --grant clock {PROGRAM} long-loop", b"LAUNCH LONG LOOP DONE", 600)
    print(f"launch rates ({where}): 18000 calls with no input, more than one 16384-call window, "
          f"end with exit (waited {waits} times) PASS", flush=True)
    out, waits, _ = launch(s, f"run --time 60000 {PROGRAM} output-flood", b"LAUNCH OUTPUT FLOOD DONE")
    require(out.count(b"." * 63) >= 1600, f"{where}: output was dropped")
    print(f"launch rates ({where}): 100 KiB of output with no input, more than one 72 KiB share, "
          f"is all written (waited {waits} times) PASS", flush=True)
    # CPU is bounded by --time, not by a slice that only input renews.
    at = len(s.log)
    began = time.monotonic()
    s.command(f"run --time 4000 {PROGRAM} spin", TOP)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        slow_wait(s, b"EIDOLON_LAUNCH_END", 60)
    out = finished(s, at)
    took = time.monotonic() - began
    m = END.search(out)
    require(m is not None and m.group(2) == b"timeout" and took >= 3.5,
            f"{where}: spin with --time 4000 ended after {took:.1f} s: {out[-600:]!r}")
    print(f"launch rates ({where}): a launch with no input computes until its deadline "
          f"({took:.1f} s for --time 4000) PASS", flush=True)
    s.command("set launch.calls_per_period 100", TOP, b"\n")
    s.command("set launch.output_per_period 16384", TOP, b"\n")
    try:
        out, waits, took = launch(s, f"run --time 60000 --grant clock {PROGRAM} call-loop", b"LAUNCH CALL LOOP DONE")
        # 1000 calls at 100 a period need at least 9 period boundaries.
        require(waits >= 5 and took >= 0.8, f"{where}: call-loop waited {waits} times in {took:.2f} s")
        print(f"launch rates ({where}): at 100 calls a period, 1000 calls wait {waits} times and take "
              f"{took:.1f} s PASS", flush=True)
        out, waits, took = launch(s, f"run --time 60000 {PROGRAM} output-flood", b"LAUNCH OUTPUT FLOOD DONE")
        require(out.count(b"." * 63) >= 1600, f"{where}: throttled output was dropped")
        # 100 KiB at 16 KiB a period needs at least 6 period boundaries.
        require(waits >= 3 and took >= 0.5, f"{where}: output-flood waited {waits} times in {took:.2f} s")
        print(f"launch rates ({where}): at 16 KiB a period, 100 KiB waits {waits} times and takes "
              f"{took:.1f} s, with nothing dropped PASS", flush=True)
        # The deadline still ends a launch that is waiting for a period.
        s.command("set launch.calls_per_period 16", TOP, b"\n")
        at = len(s.log)
        began = time.monotonic()
        s.command(f"run --time 1000 --grant clock {PROGRAM} long-loop", TOP)
        if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
            slow_wait(s, b"EIDOLON_LAUNCH_END", 60)
        out = finished(s, at)
        took = time.monotonic() - began
        m = END.search(out)
        require(m is not None and m.group(2) == b"timeout" and took < 10,
                f"{where}: a waiting launch past its deadline: {out[-800:]!r} after {took:.1f} s")
        print(f"launch rates ({where}): a launch waiting for a period still ends at its deadline "
              f"({took:.1f} s for --time 1000) PASS", flush=True)
        if where == "job":
            # A waiting job can be ended from the console.
            at = len(s.log)
            s.command(f"run --time 60000 --grant clock {PROGRAM} long-loop", TOP, b"EIDOLON_BG_START id=")
            ident = re.search(rb"EIDOLON_BG_START id=(\d+)", bytes(s.log[at:])).group(1).decode()
            time.sleep(1)
            s.command(f"end {ident}", TOP)
            if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
                slow_wait(s, b"EIDOLON_LAUNCH_END", 30)
            out = finished(s, at)
            require(b"LAUNCH LONG LOOP DONE" not in out and END.search(out) is not None,
                    f"end on a waiting job: {out[-800:]!r}")
            print(f"launch rates (job): end on a job waiting for a period ends it "
                  f"({END.search(out).group(0).decode()}) PASS", flush=True)
    finally:
        s.command("unset launch.calls_per_period", TOP, b"\n")
        s.command("unset launch.output_per_period", TOP, b"\n")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    files = {PROGRAM: (args.build_dir / "guest/launch-user.elf").read_bytes()}
    for image, smp, where in (("guest-native-smp-probe", 2, "job"),
                              ("guest-native-source", 1, "foreground")):
        run_args = argparse.Namespace(**vars(args), cpu="max", smp=smp, memory=512, image=image,
                                      selector=image, fixtures=False)
        with tempfile.TemporaryDirectory(prefix="eidolon-rates-") as tmp:
            root = Path(tmp)
            disk = root / "state.raw"
            disk.write_bytes(build_image(192, files, stable_ids=True))
            with boot(run_args, code, variables, root / "vm", disk, 512, f"launch-rates-{where}") as s:
                check(s, where)


if __name__ == "__main__":
    main()
