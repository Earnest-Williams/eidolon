import argparse
from hashlib import sha256
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from check_guest_stored_batch import IMAGE, Case, pinned_image, run_batch

ABI_PIN = "5224234241d2555bcae5e1abb89285dc8db107a5"
ADMISSION_PIN = "227d966cb7588901c06d3f36de033b85f556cc8c"
HOST_SECONDS = 60


def check(*args, **kwargs):
    return subprocess.run(args, check=True, timeout=HOST_SECONDS, **kwargs)


def require_pin(root, pin, name):
    actual = check("git", "-C", root, "rev-parse", "HEAD", capture_output=True, text=True).stdout.strip()
    if actual != pin:
        raise ValueError(f"{name}: expected {pin}, found {actual}")
    check("git", "-C", root, "diff", "--quiet", pin, "--")


def test_m1_image_boundary(compiler, admit, source, root):
    def build(array_bytes):
        declaration = f"\nsystems static j6_capacity: [{array_bytes}]u8 = {{..zero}}\n"
        return subprocess.run(
            [compiler], input=source + declaration.encode("ascii"),
            cwd=root, capture_output=True, timeout=HOST_SECONDS,
        )

    payload_window = 4 * 1024 * 1024 - 2 * 4096 - 16
    accepted = build(payload_window)
    if accepted.returncode or accepted.stderr or not accepted.stdout:
        raise ValueError(f"exact-window M1 fixture did not build: {accepted.stderr!r}")
    bounded = root / "capacity.elf"
    bounded.write_bytes(accepted.stdout)
    admission = check(admit, bounded, capture_output=True, text=True)
    if not re.search(r"\bmapped_pages=1024\s*$", admission.stdout):
        raise ValueError(f"exact-window M1 fixture did not reach 1024 mapped pages: {admission.stdout!r}")
    refused = build(payload_window + 1)
    if refused.returncode != 1 or refused.stdout or not re.fullmatch(
        rb"lub1: platform limit exceeded at byte [0-9]+\n", refused.stderr
    ):
        raise ValueError("one-byte-over M1 fixture did not refuse before emitting ELF")
    print("M1 image boundary: 1024 pages admitted, one byte over refused without output", flush=True)


def exercise(args):
    require_pin(args.lub, args.lub_pin, "Lub compiler and fixture")
    require_pin(args.abi, ABI_PIN, "Eidolon resident ABI")
    require_pin(args.admission, ADMISSION_PIN, "Eidolon admission tool")
    fixture = args.lub / "tests/bootstrap/m1_smoke.lub"
    source = fixture.read_bytes()
    with tempfile.TemporaryDirectory(prefix="eidolon-j6-m1-") as work:
        root = Path(work)
        compiler, admit = root / "lub1-eidolon", root / "elf-admit"
        check("sh", args.lub / "tools/build_lub1_eidolon.sh", compiler)
        check("sh", args.admission / "tools/build_elf_admit.sh", admit, args.abi)
        builds = []
        pages = []
        for name in ("first", "repeat"):
            build = root / name
            build.mkdir()
            result = check(compiler, input=source, cwd=build, capture_output=True,
                           env=dict(os.environ, TMPDIR=str(build)))
            if result.stderr or not result.stdout:
                raise ValueError(f"{name}: invalid compiler output {result.stderr!r}")
            image = build / "m1.elf"
            image.write_bytes(result.stdout)
            layout = check(admit, image, capture_output=True, text=True)
            mapped = re.search(r"\bmapped_pages=(\d+)\s*$", layout.stdout)
            if not mapped or not 1 <= int(mapped[1]) <= 1024:
                raise ValueError(f"{name}: missing or invalid mapped-page count: {layout.stdout!r}")
            if image.stat().st_size > 4 * 1024 * 1024:
                raise ValueError(f"{name}: stored ELF exceeds the whole-file limit")
            pages.append(int(mapped[1]))
            builds.append(image)
        image = builds[0].read_bytes()
        if image != builds[1].read_bytes() or pages[0] != pages[1]:
            raise ValueError("the two M1 Eidolon builds differ")
        sections = check("readelf", "-SW", builds[0], capture_output=True).stdout.split()
        if b".debug_line" not in sections or not (
            b".debug_frame" in sections or b".eh_frame" in sections
        ):
            raise ValueError("Eidolon M1 fixture is missing line or call-frame information")
        test_m1_image_boundary(compiler, admit, source, root)
        data = root / "fixture.input"
        data.write_bytes(b"")
        observed = run_batch(args, [Case("M1 checked struct", builds[0], data, 8000, 1048576)],
                             pinned_image(args.abi))
        expected = [{
            "name": "M1 checked struct", "console": args.expected_console,
            "status": args.expected_status, "reason": "exit", "receipt": 1,
        }]
        if observed != expected:
            raise ValueError(f"expected {expected!r}, found {observed!r}")
        digest = sha256(image).hexdigest()
        print(
            f"Q35 {args.sector}: verified M1 result, {len(image)} stored bytes, "
            f"{pages[0]} mapped pages, reproducible SHA-256 {digest}",
            flush=True,
        )


def main():
    parser = argparse.ArgumentParser(description="Run the pinned Lub M1 fixture through the J3 runner")
    parser.add_argument("--lub", required=True, type=Path)
    parser.add_argument("--lub-pin", required=True)
    parser.add_argument("--abi", required=True, type=Path)
    parser.add_argument("--admission", required=True, type=Path)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--sector", required=True, type=int, choices=(512, 4096))
    parser.add_argument("--expected-status", required=True, type=int, choices=range(256), metavar="BYTE")
    parser.add_argument("--expected-console", required=True)
    args = parser.parse_args()
    args.selector, args.cpu, args.log_tag = IMAGE, "max", "j6-m1"
    for attr in ("lub", "abi", "admission", "build_dir"):
        setattr(args, attr, getattr(args, attr).resolve())
    try:
        exercise(args)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
