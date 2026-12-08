import argparse
from pathlib import Path
import re
import tempfile
import time

from check_boot import firmware
from check_guest_native_source import frame_totals
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import FIRST, build_image

PROBE = "/work/probe"
CHANGED = "/work/changed"
MISSING = "/work/missing"
GRANT_JOB = "/work/grant-job"
GRANTED = "/work/granted"
LUAU = b"luau> "


def start(s, path, grant):
    out = s.command(f"start --resident --keep --cpu-ms 5 --memory 2097152 "
                    f"--grant {grant} {path} restart-probe", TOP)
    match = re.search(rb"EIDOLON_KEPT_START id=(\d+) restarts=0", out)
    require(match is not None, repr(out))
    return int(match[1])


def live(s, job, restarts):
    out = s.command("jobs", TOP)
    match = re.search(fr"EIDOLON_KEPT_JOB id={job} restarts={restarts} live=(\d+) ".encode(), out)
    require(match is not None and int(match[1]) > 0, repr(out))
    return int(match[1])


def observed(s, count, minimum=1):
    token = f"JOB START COUNT {count}\r\n".encode()
    deadline = time.monotonic() + 5
    while s.log.count(token) < minimum:
        require(time.monotonic() < deadline, repr(s.log[-4000:]))
        s.command("jobs", TOP)
        time.sleep(.05)


def profile(args, code, variables, root, sector):
    disk = root / f"kept-{sector}.raw"
    image = (args.build_dir / "guest/launch-user.elf").read_bytes()
    content = {PROBE: image, CHANGED: image, MISSING: image, GRANT_JOB: image, GRANTED: b"original"}
    disk.write_bytes(build_image(FIRST + 4 * (len(image)//4096 + 1) + 100, content, stable_ids=True))

    def vm(label, path=disk):
        name = f"l2-{sector}-{label}"
        return boot(args, code, variables, root/name, path, sector, name)

    with vm("install") as s:
        baseline = frame_totals(s)
        s.command(f"start --keep {PROBE} restart-probe", TOP, b"reason=keep-needs-resident")
        s.command(f"run --resident --keep {PROBE} restart-probe", TOP, b"reason=invalid-resident-options")
        s.command(f"run {PROBE} restart-probe", TOP)
        observed(s, "not-kept")
        s.command("jobs", TOP, b"EIDOLON_KEPT_JOBS count=0")
        first = start(s, PROBE, "clock,file:" + GRANTED)
        changed = start(s, CHANGED, "clock")
        missing = start(s, MISSING, "console")
        grant_job = start(s, GRANT_JOB, "file:" + GRANTED)
        observed(s, 0, 4)
        require(b"LAUNCH TIME 0 MEMORY 2097152" in s.log and b"LAUNCH CLOCK OK" in s.log,
                "stored job did not get its requested memory and grant")
        current = live(s, first, 0)
        budget = re.search(fr"EIDOLON_BG_JOB id={current} [^\r\n]+budget-ticks=(\d+)".encode(),
                           s.command("jobs", TOP))
        require(budget is not None and int(budget[1]) > 0, "missing CPU budget")
        s.command(f"revoke {current} 1", TOP, b"forget-before-revoke")
        s.command(f"end {current}", TOP, b"ended-by-console")
        out = s.command("jobs", TOP, f"id={first} restarts=0 live=0 ".encode())
        require(b"EIDOLON_KEPT_JOBS count=4" in out, out)
        for job in (changed, missing, grant_job):
            s.command(f"end {live(s, job, 0)}", TOP, b"ended-by-console")
        require(frame_totals(s) == baseline, "kept end leaked frames")

    for count in range(1, 4):
        with vm(f"cold-{count}") as s:
            for job in (first, changed, missing, grant_job):
                require(f"EIDOLON_KEPT_RESTART id={job} restarts={count}".encode() in s.log, s.log)
                live(s, job, count)
            observed(s, count, 4)
            require(b"LAUNCH TIME 0 MEMORY 2097152" in s.log
                    and b"LAUNCH CAPS console clock file" in s.log
                    and s.log.count(b"LAUNCH FILE original EOF") == 2
                    and b"LAUNCH ARGS 2 /work/probe restart-probe" in s.log, s.log)
            current = live(s, first, count)
            result = s.command("jobs", TOP)
            require(re.search(fr"EIDOLON_BG_JOB id={current} [^\r\n]+budget-ticks=".encode()
                              + budget[1] + rb" ", result) is not None, result)
            if count != 3:
                continue
            s.command(f"forget {first}", TOP, f"EIDOLON_KEPT_FORGOTTEN id={first}".encode())
            s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=4")
            s.command(f"revoke {current} 1", TOP, b"EIDOLON_BG_GRANT_REVOKED")
            for job in (current, live(s, changed, count), live(s, missing, count), live(s, grant_job, count)):
                s.command(f"end {job}", TOP, b"ended-by-console")
            before = s.command("identity " + CHANGED, TOP)
            s.command("eid", LUAU)
            s.command('print(pcall(function() fs.begin(); fs.write("changed","different bytes"); fs.write("granted","edited grant"); fs.seal() end))',
                      LUAU, b"true")
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit", TOP, b"EIDOLON_GUEST_PUBLISHED")
            require(s.command("identity " + CHANGED, TOP) == before, "write replaced the object identity")
            s.command("eid-cap-dir /work", LUAU)
            s.command('h=fs.granted(); fs.dir_rename(h,"missing","renamed"); fs.dir_seal(h)', LUAU)
            s.command(":quit", TOP, b"DRAFT_READY")
            s.command("commit 891", TOP, b"PUBLISHED")

    with vm("refused") as s:
        require(f"EIDOLON_KEPT_ATTEMPT id={first} ".encode() not in s.log, s.log)
        require(b"EIDOLON_KEPT_RESTART " not in s.log, s.log)
        require(b"reason=kept-executable-changed" in s.log, s.log)
        require(b"reason=kept-executable-missing" in s.log, s.log)
        require(b"reason=kept-file-changed" in s.log, s.log)
        out = s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
        for job in (changed, missing, grant_job):
            require(f"id={job} restarts=3 live=0 ".encode() in out, out)

    disk = root / f"corrupt-{sector}.raw"
    disk.write_bytes(build_image(FIRST + len(image)//4096 + 100,
                                 {PROBE: image, "/system/jobs": b"not a table"}, stable_ids=True))
    with vm("corrupt", disk) as s:
        require(b"EIDOLON_KEPT_UNAVAILABLE reason=invalid-job-table" in s.log, s.log)
        s.command(f"start --resident --keep {PROBE} restart-probe", TOP, b"reason=invalid-job-table")
        s.command(f"forget 1", TOP, b"reason=invalid-job-table")
        s.command("jobs", TOP, b"EIDOLON_KEPT_UNAVAILABLE reason=invalid-job-table")
        s.command(f"run {PROBE} restart-probe", TOP)
        observed(s, "not-kept")
        # forget all is the way out: it publishes an empty table.
        s.command("forget all", TOP, b"EIDOLON_KEPT_FORGOTTEN all count=0")
        s.command("jobs", TOP, b"EIDOLON_KEPT_JOBS count=0")
        s.command(f"start --resident --keep {PROBE} restart-probe", TOP, b"EIDOLON_KEPT_START id=1 restarts=0")
        observed(s, 0)
        out = s.command("forget all", TOP, b"EIDOLON_KEPT_FORGOTTEN all count=1")
        require(b"EIDOLON_KEPT_JOBS" not in out, out)
        s.command("jobs", TOP, b"EIDOLON_KEPT_JOBS count=0")
    with vm("corrupt-cleared", disk) as s:
        require(b"EIDOLON_KEPT_UNAVAILABLE" not in s.log and b"EIDOLON_KEPT_ATTEMPT" not in s.log, s.log)

    print(f"Q35 kept jobs {sector}: three cold restarts, call 30, saved budget/grants, "
          "forget, changed/missing executable, changed file grant, corrupt table cleared by forget all "
          "and frame recovery PASS", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-l2-") as temp:
        for sector in (args.sector,) if args.sector else (512, 4096):
            profile(args, code, variables, Path(temp), sector)


if __name__ == "__main__":
    main()
