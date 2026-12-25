import argparse
import os
from pathlib import Path
import re
import tempfile
import time

from check_boot import firmware
from check_guest_launch import ended, refused
from check_guest_native_source import frame_totals
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


PROGRAM = "/work/bin/test.elf"


def resident_job(s, budget, mode, memory):
    out = s.command(f"start --resident --cpu-ms {budget} --memory {memory} {PROGRAM} {mode}", TOP)
    match = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
    require(match is not None, repr(out))
    return match[1].decode()


def stats(s, job):
    out = s.command("jobs", TOP)
    match = re.search(
        rb"EIDOLON_BG_JOB id=" + job.encode() +
        rb" resident periods=(\d+) calls=(\d+) peak-ticks=(\d+) budget-ticks=(\d+) age-ms=(\d+) backing-faults=(\d+)", out
    )
    require(match is not None, repr(out))
    periods, calls, peak, budget, age, faults = map(int, match.groups())
    require(0 <= peak <= budget and calls + faults <= periods * 1024, repr(out))
    return periods, calls, peak, budget, age, faults


def check_burst(s, baseline, sector):
    memory = 128 * 1024 * 1024
    pages = memory // 4096
    job = resident_job(s, 50, "resident-touch", memory)
    if b"RESIDENT DEMAND BEGIN" not in s.log:
        s.wait(b"RESIDENT DEMAND BEGIN")
    progressing = False
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline and b"RESIDENT DEMAND READY" not in s.log:
        observed = stats(s, job)
        if 0 < observed[5] < pages:
            s.command("generation", TOP, b"generation ")
            progressing = True
            break
    require(progressing and b"RESIDENT DEMAND READY" not in s.log,
            "console command did not complete during first-touch backing")
    s.wait(b"RESIDENT DEMAND READY")
    periods, calls, _, _, _, faults = stats(s, job)
    require(faults == pages and periods >= (calls + faults + 1023) // 1024,
            repr((periods, calls, faults)))
    s.command(f"end {job}", TOP, b"reason=ended-by-console")
    require(frame_totals(s) == baseline, "resident first-touch burst did not return frames")
    print(f"Q35 resident first-touch {sector}: {faults} backing entries met rate limit, console responsive and frames returned PASS",
          flush=True)


def check(a, code, variables, sector):
    image = (a.build_dir / "guest/launch-user.elf").read_bytes()
    with tempfile.TemporaryDirectory(prefix="eid-resident-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(256, {PROGRAM: image}, stable_ids=True))
        with boot(a, code, variables, root / "live", disk, sector, f"resident-{sector}") as s:
            baseline = frame_totals(s)
            check_burst(s, baseline, sector)
            if a.first_touch_only:
                return
            refused(s, f"run --resident {PROGRAM}", b"invalid-resident-options")
            refused(s, f"start --resident --time 1000 {PROGRAM}", b"invalid-resident-options")
            refused(s, f"start --resident --cpu-ms 51 {PROGRAM}", b"invalid-resident-budget")
            refused(s, f"start --cpu-ms 5 {PROGRAM}", b"invalid-resident-options")
            refused(s, f"start --resident --grant spawn {PROGRAM}", b"invalid-resident-options")
            refused(s, f"start --grant write:/work/out.txt {PROGRAM}", b"write-needs-foreground-launch")
            require(frame_totals(s) == baseline, "resident option refusal leaked frames")
            spin = resident_job(s, 3, "spin", 0)
            time.sleep(0.8)
            periods, _, peak, budget, _, _ = stats(s, spin)
            require(periods >= 3 and peak >= budget * 95 // 100 and budget == 187500,
                    repr((periods, peak, budget)))
            s.command(f"end {spin}", TOP, b"reason=ended-by-console")
            require(frame_totals(s) == baseline, "ending resident spin did not return frames")
            began = time.monotonic()
            job = resident_job(s, 10, "resident-loop", 4096)
            first = stats(s, job)
            next_probe = began
            for _ in range(3):
                before = stats(s, job)
                ended(s, f"run --ap 1 --time 500 {PROGRAM} spin", 0, "timeout")
                during = stats(s, job)
                require(during[1] > before[1], "resident made no progress during an AP foreground launch")
                time.sleep(max(0, next_probe + 31 - time.monotonic()))
                after = stats(s, job)
                require(after[0] > first[0] and after[1] > first[1],
                        f"no resident progress beside foreground launch: {first}, {after}")
                first = after
                next_probe += 31
            while after[4] < 90000 and time.monotonic() - began < 120:
                time.sleep(1)
                after = stats(s, job)
            require(after[1] >= 20000 and after[3] == 625000 and after[4] >= 90000,
                    repr(after))
            require(b"LAUNCH TIME 0 MEMORY 4096" in s.log and b"RESIDENT MEMORY LIMIT OK" in s.log,
                    "resident startup or memory-limit witness missing")
            s.command(f"end {job}", TOP, b"reason=ended-by-console")
            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
            require(frame_totals(s) == baseline, "ending resident launch did not return frames")
        print(f"Q35 resident launch {sector}: 90 seconds, {after[1]} calls, CPU and memory budgets, "
              "foreground timeout and frame return PASS", flush=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--sector", type=int, choices=(512, 4096))
    p.add_argument("--first-touch-only", action="store_true")
    a = p.parse_args()
    a.selector, a.cpu, a.smp = "guest-native-smp-probe", "max", 2
    code, variables = firmware()
    for sector in (a.sector,) if a.sector else (512, 4096):
        check(a, code, variables, sector)


if __name__ == "__main__":
    main()
