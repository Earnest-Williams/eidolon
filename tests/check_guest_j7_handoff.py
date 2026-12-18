#!/usr/bin/env python3
"""J7, Eidolon side: Lub's scalar and AVX2 XOR components through the build
handoff, with the compiler run outside Eidolon.

Lub's Eidolon-target compiler is built for both hardware profiles and
compiles the shared XOR program with each kernel. On each Q35 CPU profile
the harness reads the CPU Eidolon reports, selects the variant for it,
and stages it with the J5 builder; the trial runs the exact bytes against
the kernel's vectors and promotes it. On a CPU without AVX2 the AVX2
variant is staged first and its trial is refused, leaving nothing active.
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
sys.path.insert(0, str(ROOT / "tests"))

from check_boot import firmware
from check_guest_build_handoff import fixtures, marker, require, vector_digest
from check_guest_worker import TOP, boot
from mkefs import build_image


def variants(lub, directory):
    """Both XOR variants, compiled for Eidolon by the matching compiler."""
    common = (lub / "tests/j7/xor-common.lub").read_bytes()
    out = {}
    for profile, unit in (("scalar", "xor-scalar.lub"), ("avx2", "xor-avx2.lub")):
        compiler = directory / f"lub1-eidolon-{profile}"
        subprocess.run(["sh", str(lub / "tools/build_lub1_eidolon.sh"), str(compiler)], cwd=lub, check=True,
                       env=os.environ | {"LUB1_HARDWARE_PROFILE": profile})
        source = common + (lub / "tests/j7" / unit).read_bytes()
        built = subprocess.run([str(compiler)], input=source, capture_output=True, check=True)
        require(built.stdout.startswith(b"\x7fELF") and not built.stderr, f"{profile}: no ELF")
        out[profile] = (built.stdout, sha256(source).hexdigest())
    scalar_refusal = subprocess.run([str(directory / "lub1-eidolon-scalar")],
                                    input=common + (lub / "tests/j7/xor-avx2.lub").read_bytes(),
                                    capture_output=True)
    require(scalar_refusal.returncode == 1 and b"requires AVX2" in scalar_refusal.stderr,
            "the scalar compiler accepted AVX2 code")
    return out


def exercise(args, code, variables, root, files, built, cpu, sector):
    files = dict(files)
    for profile, (elf, source_hash) in built.items():
        files[f"/work/xor-{profile}.elf"] = elf
        files[f"/work/record-{profile}"] = (
            f"ok; Lub x86_64-none-elf {profile}; recipe J7; source sha256={source_hash}\n".encode())
    disk = root / "state.raw"
    disk.write_bytes(build_image(512, files, stable_ids=True))
    run_args = argparse.Namespace(**vars(args), cpu=cpu)
    with boot(run_args, code, variables, root / "vm", disk, sector, f"j7-{cpu}-{sector}") as s:
        m = re.search(rb"EIDOLON_CPU_PROFILE .*? avx2=([01])", s.log)
        require(m is not None, f"{cpu}: no CPU profile line")
        has_avx2 = m.group(1) == b"1"
        chosen = "avx2" if has_avx2 else "scalar"

        def stage(profile):
            elf = built[profile][0]
            text = s.command(f"handoff build /work/builder.elf /work/xor-{profile}.elf /work/record-{profile}",
                             TOP, marker("SEALED", elf))
            require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in text, f"{cpu}: {profile} builder failed")

        s.command("handoff status", TOP, b"EIDOLON_HANDOFF_ACTIVE none\r\n")
        if not has_avx2:
            stage("avx2")
            text = s.command("handoff trial", TOP, b"EIDOLON_HANDOFF_REFUSED reason=")
            require(b"EIDOLON_GUEST_REVOKED fault=06" in text,
                    f"{cpu}: the AVX2 variant did not fault on a CPU without AVX2: {text!r}")
            s.command("handoff status", TOP, b"EIDOLON_HANDOFF_ACTIVE none\r\n")
        stage(chosen)
        s.command("handoff trial", TOP, marker("PROMOTED", built[chosen][0]))
        s.command("handoff status", TOP, marker("ACTIVE", built[chosen][0]))
        s.command("handoff run", TOP, marker("CONFIRMED", built[chosen][0]))
    print(f"J7 {cpu} ({'AVX2' if has_avx2 else 'no AVX2'}), {sector}-byte sectors: selected, validated "
          f"and promoted the {chosen} variant" + ("" if has_avx2 else "; the AVX2 variant was refused")
          + " PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--lub", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    args.selector = "guest-build-handoff"
    lub = args.lub.resolve()
    del args.lub
    code, variables = firmware()
    vector_digest()
    with tempfile.TemporaryDirectory(prefix="eidolon-j7-") as temp:
        root = Path(temp)
        built = variants(lub, root)
        files = fixtures(root)
        for cpu in ("Haswell", "IvyBridge"):
            for sector in (512, 4096):
                state = root / f"{cpu}-{sector}"
                state.mkdir()
                exercise(args, code, variables, state, files, built, cpu, sector)


if __name__ == "__main__":
    main()
