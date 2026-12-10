#!/usr/bin/env python3
"""Compare the pinned S3 specification model with Lub executables on Q35."""

import argparse
from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from check_guest_stored_batch import Case, IMAGE, pinned_image, run_batch

LUB_PIN = "6d8ae87b18a1e178edc11ae71db8eb1a442d8239"
EIDOLON_ABI_PIN = "5224234241d2555bcae5e1abb89285dc8db107a5"
EIDOLON_ADMISSION_TOOL_PIN = "227d966cb7588901c06d3f36de033b85f556cc8c"
IMAGE_BYTES = 4 * 1024 * 1024
CONSOLE_BYTES = 73728
TIME_MS = 8000
MEMORY_BYTES = 1048576
REFUSAL = {
    "syntax": b"invalid or unsupported source",
    "limit": b"bootstrap limit exceeded",
    "platform": b"platform limit exceeded",
}
DIAGNOSTIC = re.compile(rb"lub1: ([^\r\n]+) at byte [0-9]+\n")
HAND_COUNT = 388
CORPUS_SEEDS = (1, 20261205)
PROBES = (
    (
        "J4 ordered fds",
        br'''systems function main(): i32
    sys_write(1, "one\n")
    sys_write(2, "two\t")
    sys_write(1, "three\x00")
    return 17
end''',
        (17, "exit", "one\ntwo\tthree?\n"),
    ),
    (
        "J4 ordered trap",
        br'''systems function main(): i32
    sys_write(2, "first ")
    sys_write(1, "second ")
    return 2147483647 + 1
end''',
        (134, "exit", "first second lub1: i32 overflow '+' at byte %d\n"),
    ),
)


def command(*argv, **kwargs):
    return subprocess.run(argv, check=True, timeout=30, **kwargs)


def require_pin(root, pin, description):
    head = command("git", "-C", root, "rev-parse", "HEAD", capture_output=True, text=True).stdout.strip()
    if head != pin:
        raise ValueError(f"{description}: expected {pin}, got {head}")
    command("git", "-C", root, "diff", "--quiet", pin, "--")


def expected(model, source, feed):
    try:
        parser = model.Parser(source)
        parser.chunk()
    except model.Reject as exc:
        return ("refusal", exc.kind)
    if parser.data >= IMAGE_BYTES:
        return ("refusal", "platform")
    ordered = bytearray()

    class ReadGrantMachine(model.Machine):
        def builtin(self, name, args):
            if name == "sys_read" and args[0] == 0:
                fd, view = args
                if view.n > 4096:
                    args = [fd, model.View(view.store, view.off, 4096)]
            return super().builtin(name, args)

    machine = ReadGrantMachine(parser, 200_000, feed)
    machine.stdout = machine.stderr = ordered
    try:
        status = machine.call("main", [])
    except model.Exit as exc:
        status = exc.status
    except model.Trap as exc:
        status = 134
        ordered.extend(f"lub1: {exc.check} at byte {exc.offset}\n".encode("ascii"))
    except (TimeoutError, model.Deep, model.Unmodelled) as exc:
        raise ValueError(f"specification model did not determine the result ({type(exc).__name__})") from exc
    if type(status) is not int or len(ordered) > CONSOLE_BYTES:
        raise ValueError("specification outcome does not fit the tested platform profile")
    console = bytes(b if b in (9, 10) or 32 <= b < 127 else 63 for b in ordered)
    if console and not console.endswith(b"\n"):
        console += b"\n"
    return ("run", status & 255, "exit", console.decode("ascii"))


def compile_case(compiler, cwd, name, source, want):
    run = subprocess.run([compiler], input=source, cwd=cwd,
                         env=dict(os.environ, TMPDIR=str(cwd)), capture_output=True, timeout=30)
    if want[0] == "refusal":
        diagnostic = DIAGNOSTIC.fullmatch(run.stderr)
        if (run.returncode != 1 or run.stdout or not diagnostic or
                diagnostic[1] != REFUSAL[want[1]]):
            raise ValueError(f"{name}: expected {want[1]} refusal with no ELF; got "
                             f"status={run.returncode}, bytes={len(run.stdout)}, diagnostic={run.stderr!r}")
        return None
    if run.returncode or run.stderr or not run.stdout:
        raise ValueError(f"{name}: compiler did not produce the expected ELF: {run.returncode} {run.stderr!r}")
    return run.stdout


def conformance(args, model, fixtures, hand_cases, work):
    compiler, admit = work / "lub1-eidolon", work / "elf-admit"
    command("sh", args.lub_pin / "tools/build_lub1_eidolon.sh", compiler)
    command("sh", args.admission_tool / "tools/build_elf_admit.sh", admit, args.eidolon_abi)
    if hand_cases != HAND_COUNT:
        raise ValueError(f"expected all {HAND_COUNT} hand cases, got {hand_cases}")
    programs = []
    wants = {}
    counts = Counter()
    platform = set()
    layer_check = set()

    def prepare(name, source, feed, expected_probe=None):
        want = expected(model, source, feed)
        if expected_probe is not None and want != ("run", *expected_probe):
            raise ValueError(f"{name}: ordered-stream oracle returned {want!r}, expected {expected_probe!r}")
        if name == "array 1 GiB + 1":
            if want != ("refusal", "limit"):
                raise ValueError("the language limit did not take precedence over the platform limit")
            layer_check.add(name)
        image = compile_case(compiler, work, name, source, want)
        if image is None:
            counts[want[1]] += 1
            if want[1] == "platform":
                platform.add(name)
            return
        i = len(programs)
        elf, data = work / f"{i}.elf", work / f"{i}.in"
        elf.write_bytes(image)
        admission = subprocess.run([admit, elf], capture_output=True, timeout=15)
        if admission.returncode:
            raise ValueError(f"{name}: pinned J0 admission refused the ELF: {admission.stderr!r}")
        data.write_bytes(feed)
        programs.append(Case(name, elf, data, TIME_MS, MEMORY_BYTES))
        wants[name] = want[1:]
        counts["run"] += 1

    for name, source, feed, edge in fixtures(args.count, args.seed):
        counts["hand" if edge else "generated"] += 1
        prepare(name, source, feed)
    if (counts["hand"], counts["generated"]) != (HAND_COUNT, args.count):
        raise ValueError(f"unexpected corpus totals: {counts}")
    if layer_check != {"array 1 GiB + 1"}:
        raise ValueError("the S3 over-limit case is missing")
    if platform != {"array 1 GiB", "data limit exact"}:
        raise ValueError(f"expected the two exact 1 GiB platform refusals, got {sorted(platform)!r}")
    if counts["hand"] + counts["generated"] != sum(counts[k] for k in ("run", "syntax", "limit", "platform")):
        raise ValueError(f"corpus classifications do not balance: {counts}")
    corpus_runs = counts["run"]
    for name, source, (status, reason, console) in PROBES:
        if name == "J4 ordered trap":
            console %= source.index(b"+")
        prepare(name, source, b"", (status, reason, console))
    print(f"seed {args.seed}: {counts['hand']} hand cases + {counts['generated']} generated; "
          f"{corpus_runs} runnable, {counts['syntax'] + counts['limit']} language refusals, "
          f"{counts['platform']} platform refusals; Q35 {args.sector} starting", flush=True)
    observed = run_batch(args, programs, pinned_image(args.eidolon_abi))
    if len(observed) != len(programs):
        raise ValueError(f"Q35 {args.sector}: expected {len(programs)} results, got {len(observed)}")
    for result, case in zip(observed, programs, strict=True):
        got = (result["status"], result["reason"], result["console"])
        if result["name"] != case.name or got != wants[case.name]:
            raise ValueError(f"Q35 {args.sector}, seed {args.seed}, {case.name}: result {result!r}, "
                             f"expected {wants[case.name]!r}")
    print(f"Q35 {args.sector}, seed {args.seed}: {corpus_runs}/{corpus_runs} S3 program results, "
          f"{len(PROBES)} ordered-output probes and all compile refusals matched", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lub-pin", required=True, type=Path)
    parser.add_argument("--eidolon-abi", required=True, type=Path)
    parser.add_argument("--admission-tool", required=True, type=Path)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--seed", required=True, type=int, choices=CORPUS_SEEDS)
    parser.add_argument("--sector", required=True, type=int, choices=(512, 4096))
    parser.add_argument("--count", type=int, default=3000)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    if args.count < 0:
        parser.error("--count must be nonnegative")
    try:
        args.lub_pin = args.lub_pin.resolve(strict=True)
        args.eidolon_abi = args.eidolon_abi.resolve(strict=True)
        args.admission_tool = args.admission_tool.resolve(strict=True)
        args.build_dir = args.build_dir.resolve()
        require_pin(args.lub_pin, LUB_PIN, "Lub compiler and corpus")
        require_pin(args.eidolon_abi, EIDOLON_ABI_PIN, "Eidolon ABI")
        require_pin(args.admission_tool, EIDOLON_ADMISSION_TOOL_PIN, "Eidolon J0 admission tool")
        subprocess.run(["make", "-j4", f"OUT={args.build_dir}", str(args.build_dir / IMAGE / "BOOTX64.EFI")],
                       cwd=args.eidolon_abi, check=True, timeout=180)
        args.selector = IMAGE
        args.cpu = "max"
        args.log_tag = f"j4-s3-{args.seed}"
        sys.path.insert(0, str(args.lub_pin / "tests/bootstrap"))
        import lub0_model
        from differential import CASES
        from differential_lub1 import fixtures

        sys.setrecursionlimit(max(sys.getrecursionlimit(), 50_000))
        with tempfile.TemporaryDirectory(prefix="eidolon-j4-") as work:
            conformance(args, lub0_model, fixtures, len(CASES), Path(work))
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
