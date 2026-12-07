import argparse
import re
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
GUEST = ROOT / "guest"
INCLUDE = re.compile(rb'#include "(kernel_[a-z_]+\.inc)"\n')


def reconstruct():
    parts = []
    expanded = []
    for line in (GUEST / "guest_kernel.c").read_bytes().splitlines(keepends=True):
        include = INCLUDE.fullmatch(line)
        if not include:
            expanded.append(line)
            continue
        part = GUEST / include[1].decode("ascii")
        data = part.read_bytes()
        if not data.endswith(b"\n") or any(
            INCLUDE.fullmatch(nested) for nested in data.splitlines(keepends=True)
        ):
            raise SystemExit(f"invalid guest kernel part: {part.name}")
        parts.append(part)
        expanded.append(data)
    if not parts or len(set(parts)) != len(parts) or set(parts) != set(GUEST.glob("kernel_*.inc")):
        raise SystemExit("every guest kernel part must be included exactly once")
    return b"".join(expanded), parts


def check_incremental(make, build_dir, parts):
    def check(image, expected, part=None):
        argv = [make, "--no-print-directory", "-q", f"OUT={build_dir}"]
        if part:
            argv.extend(["-W", str(part.relative_to(ROOT))])
        dirty = subprocess.run(argv + [str(build_dir / image / "BOOTX64.EFI")], cwd=ROOT).returncode
        if dirty != expected:
            raise SystemExit(f"{image} with {part and part.name}: make -q gave {dirty}, expected {expected}")

    images = {"boot": 0, "guest-worker": 1, "guest-model-link": 1}
    for image in images:
        check(image, 0)
    for part in parts:
        for image, expected in images.items():
            check(image, expected, part)
    print(f"Guest kernel parts: {len(parts)} fragments, incremental dependencies PASS")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--make", default="make")
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    parser.add_argument("--verify-original", action="store_true")
    args = parser.parse_args()
    original, parts = reconstruct()
    if args.verify_original:
        if original != sys.stdin.buffer.read():
            raise SystemExit("reconstructed guest kernel differs from the original")
        print(f"Guest kernel parts: {len(original.splitlines())} original lines byte-identical PASS")
    else:
        check_incremental(args.make, args.build_dir, parts)


if __name__ == "__main__":
    main()
