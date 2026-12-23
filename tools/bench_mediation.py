#!/usr/bin/env python3
"""Measure what CPU mediation costs on real workloads (docs/cpu-mediation-study.md).

Boots the multiprocessor probe image once per CPU model and runs each workload
under each launch mode, a few times, reporting the host's wall-clock time per
launch, the kernel's stepped-instruction count, the busiest stepped pages and
the mediation counts from EIDOLON_LAUNCH_END.

Workloads:
- the native Luau script runner (native-script.elf, as the colleague and
  resident Luau gates store it) running tools/bench/*.luau: start-up, a
  compute loop with tables, and string formatting and matching;
- the launch fixture (launch-user.elf, a guarded image) making many calls.

Modes are launch options: native (--cpu native), virtual (the default),
exact (--cpu exact) and record (--record, which runs exact).

Under TCG, timings measure QEMU's emulation as much as Eidolon: a trap costs
far less, relative to an instruction, than on a CPU. Read ratios between modes
on the same run, and don't treat the absolute times as hardware numbers.
"""

from __future__ import annotations

import argparse
import os
import select
import re
import statistics
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

import orjson

ROOT: Path = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from check_boot import firmware  # noqa: E402
from check_guest_worker import TOP, boot  # noqa: E402
from mkefs import FIRST, build_image  # noqa: E402

LU: str = "/work/bin/luau.elf"
WORKLOADS: dict[str, str] = {
    "luau-startup": f"--grant file:/work/bench/startup.luau --time 60000 {LU}",
    "luau-compute": f"--grant file:/work/bench/compute.luau --time 60000 --memory 33554432 {LU}",
    "luau-strings": f"--grant file:/work/bench/strings.luau --time 60000 --memory 33554432 {LU}",
    "launch-calls": "--time 60000 /work/bin/launch.elf replay-calls",
}
MODES: dict[str, str] = {
    "native": "--cpu native",
    "virtual": "",
    "exact": "--cpu exact",
    "record": "--record",
}
END: re.Pattern[bytes] = re.compile(rb"EIDOLON_LAUNCH_END [^\r\n]*")
PROFILE: re.Pattern[bytes] = re.compile(rb"EIDOLON_STEP_PROFILE page=([0-9a-f]+) stepped=(\d+)")


def launch(s: Any, command: str, seconds: float) -> tuple[float, bytes]:
    """Run command and wait for its end, however long, up to seconds."""
    start: int = len(s.log)
    began: float = time.monotonic()
    s.command(command, TOP)
    while True:
        tail: bytes = bytes(s.log[start:])
        at: int = tail.rfind(b"EIDOLON_LAUNCH_END")
        if at >= 0 and b"\n" in tail[at:]:
            s.offset = len(s.log)
            return time.monotonic() - began, tail
        if b"EIDOLON_LAUNCH_REFUSED" in tail:
            raise RuntimeError(f"{command}: {tail[-600:]!r}")
        if time.monotonic() - began > seconds:
            raise TimeoutError(command)
        # Read the serial directly: Serial.wait moves its offset past a
        # marker, so waiting for the end's newline through it would stall.
        ready, _, _ = select.select([s.vm.stdout], [], [], 0.05)
        if ready:
            chunk: bytes = os.read(s.vm.stdout.fileno(), 8192)
            if not chunk:
                raise RuntimeError(f"{command}: serial ended {tail[-600:]!r}")
            s.log.extend(chunk)


def field(end: bytes, name: str) -> int:
    m = re.search(rb" " + name.encode() + rb"=(\d+)", end)
    return int(m.group(1)) if m else 0


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", default="pc-q35-7.2")
    p.add_argument("--qemu", default="qemu-system-x86_64")
    p.add_argument("--accel", default="tcg", choices=("tcg", "kvm"))
    p.add_argument("--cpu", default="Haswell")
    p.add_argument("--repeat", type=int, default=3)
    p.add_argument("--workload", action="append", choices=sorted(WORKLOADS))
    p.add_argument("--mode", action="append", choices=sorted(MODES))
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    workloads: list[str] = args.workload or list(WORKLOADS)
    modes: list[str] = args.mode or list(MODES)
    files: dict[str, bytes] = {
        LU: (args.build_dir / "guest/native-script.elf").read_bytes(),
        "/work/bin/launch.elf": (args.build_dir / "guest/launch-user.elf").read_bytes(),
    }
    for script in (ROOT / "tools/bench").glob("*.luau"):
        files[f"/work/bench/{script.name}"] = script.read_bytes()
    ns = argparse.Namespace(
        machine=args.machine,
        build_dir=args.build_dir,
        qemu=args.qemu,
        accel=args.accel,
        cpu=args.cpu,
        smp=2,
        memory=512,
        image="guest-native-smp-probe",
        selector="guest-native-smp-probe",
        fixtures=False,
    )
    code, variables = firmware()
    rows: list[dict[str, object]] = []
    size: int = FIRST + sum(len(b) for b in files.values()) // 4096 + 512
    with tempfile.TemporaryDirectory(prefix="eidolon-bench-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(size, files, stable_ids=True))
        with boot(ns, code, variables, root / "vm", disk, 512, "bench") as s:
            for workload in workloads:
                for mode in modes:
                    times: list[float] = []
                    end: bytes = b""
                    profile: list[tuple[str, int]] = []
                    status: str = "exit"
                    for _ in range(args.repeat):
                        command = f"run {MODES[mode]} {WORKLOADS[workload]}".replace("  ", " ")
                        seconds, out = launch(s, command, 900.0)
                        ends = END.findall(out)
                        end = ends[-1] if ends else b""
                        times.append(seconds)
                        profile = [(f"{int(a, 16):#x}", int(n)) for a, n in PROFILE.findall(out)]
                        if b"reason=exit" not in end:
                            reason = re.search(rb"reason=([a-z-]+)", end)
                            status = reason.group(1).decode() if reason else "no-end"
                            break
                        status = "exit"
                    row: dict[str, object] = {
                        "workload": workload,
                        "mode": mode,
                        "status": status,
                        "seconds_median": round(statistics.median(times), 3),
                        "seconds": [round(t, 3) for t in times],
                        "stepped": field(end, "stepped"),
                        "mediated_guard": field(end, "mediated-guard"),
                        "mediated_step": field(end, "mediated-step"),
                        "mediated_fault": field(end, "mediated-fault"),
                        "step_pages": sorted(profile, key=lambda x: -x[1])[:4],
                    }
                    rows.append(row)
                    print(
                        f"{workload:13} {mode:8} {status:12} {row['seconds_median']:8.2f}s "
                        f"stepped={row['stepped']} pages={row['step_pages']}",
                        flush=True,
                    )
    if args.json:
        args.json.write_bytes(
            orjson.dumps(
                {"cpu": args.cpu, "accel": args.accel, "rows": rows}, option=orjson.OPT_INDENT_2
            )
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
