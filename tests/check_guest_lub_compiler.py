"""The Lub compiler, built for Eidolon, runs as a stored program (M1).

lub1 declares about 167 MiB of zero-filled statics. Stage M1 of
docs/native-memory-plan.md maps them as anonymous memory under the launch's
memory budget, so the compiler is admitted and runs. This builds lub1 for
the Eidolon target at a pinned Lub revision, compiles a small program with
it on Q35, and requires console output identical to the same compiler's
output on Linux, as the resident renders it.
"""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from check_guest_stored_batch import IMAGE, Case, run_batch

HOST_SECONDS = 120
PAGE = 4096
MIB = 1024 * 1024
IMAGE_PAGES = 1024
# More statics than the 4 MiB image window could ever hold.
STATICS_FLOOR = 100 * MIB
TIME_MS = 60000


def check(*args, **kwargs):
    return subprocess.run(args, check=True, timeout=HOST_SECONDS, **kwargs)


def require_pin(root, pin):
    actual = check("git", "-C", root, "rev-parse", "HEAD", capture_output=True, text=True).stdout.strip()
    if actual != pin:
        raise ValueError(f"Lub: expected {pin}, found {actual}")
    check("git", "-C", root, "diff", "--quiet", pin, "--")


def eidolon_source(lub):
    """lub1's own source with the Eidolon platform unit, in manifest order."""
    units = (lub / "bootstrap/lub1/manifest").read_text(encoding="ascii").splitlines()
    parts = []
    for unit in units:
        path = lub / "platform/eidolon/s3.lub" if unit == "@platform" else lub / "bootstrap/lub1" / unit
        parts.append(path.read_bytes())
    return b"".join(parts)


def rendered(output):
    """Console text as the resident shows it: other bytes become '?'."""
    text = "".join(chr(b) if b in (9, 10) or 32 <= b < 127 else "?" for b in output)
    return text if text.endswith("\n") else text + "\n"


def exercise(args):
    require_pin(args.lub, args.lub_pin)
    with tempfile.TemporaryDirectory(prefix="eidolon-lub-compiler-") as work:
        root = Path(work)
        host, admit = root / "lub1-eidolon", root / "elf-admit"
        check("sh", args.lub / "tools/build_lub1_eidolon.sh", host)
        check("sh", ROOT / "tools/build_elf_admit.sh", admit)
        compiled = check(host, input=eidolon_source(args.lub), cwd=root, capture_output=True)
        if compiled.stderr or not compiled.stdout:
            raise ValueError(f"lub1 for Eidolon did not build: {compiled.stderr!r}")
        compiler = root / "lub1.elf"
        compiler.write_bytes(compiled.stdout)
        layout = check(admit, compiler, capture_output=True, text=True).stdout
        found = re.search(r"\bstatic_pages=(\d+) mapped_pages=(\d+)\s*$", layout)
        if not found:
            raise ValueError(f"elf-admit did not describe lub1: {layout!r}")
        statics, pages = int(found[1]), int(found[2])
        if statics * PAGE < STATICS_FLOOR or not 1 <= pages <= IMAGE_PAGES:
            raise ValueError(f"lub1 is not the large-statics case M1 is for: {layout!r}")
        memory = (statics * PAGE + MIB - 1) // MIB * MIB + 4 * MIB

        program = args.lub / "tests/bootstrap/m1_smoke.lub"
        expected = check(host, input=program.read_bytes(), cwd=root, capture_output=True)
        if expected.stderr or not expected.stdout:
            raise ValueError(f"the Linux build did not compile the fixture: {expected.stderr!r}")
        observed = run_batch(args, [Case("lub1 compiles m1_smoke", compiler, program, TIME_MS, memory)])
        wanted = [{
            "name": "lub1 compiles m1_smoke", "console": rendered(expected.stdout),
            "status": 0, "reason": "exit", "receipt": 1,
        }]
        if observed != wanted:
            summary = [{k: v for k, v in row.items() if k != "console"} for row in observed]
            raise ValueError(f"lub1 on Eidolon differed from Linux: {summary!r}")
        print(
            f"Q35 {args.sector}: lub1 with {statics * PAGE // MIB} MiB of statics in a "
            f"{memory // MIB} MiB budget compiled m1_smoke to the same "
            f"{len(expected.stdout)} bytes as on Linux "
            f"(SHA-256 {sha256(expected.stdout).hexdigest()}) PASS",
            flush=True,
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--lub", required=True, type=Path)
    parser.add_argument("--lub-pin", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--sector", required=True, type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.cpu, args.log_tag = IMAGE, "max", "j7-lub1"
    for attr in ("lub", "build_dir"):
        setattr(args, attr, getattr(args, attr).resolve())
    try:
        exercise(args)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
