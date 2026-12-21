#!/usr/bin/env python3
"""Compile independent fixtures and exercise the J3 runner through its CLI."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FLAGS = [
    "--target=x86_64-none-elf", "-std=c11", "-O2", "-ffreestanding", "-fno-pie",
    "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-ident",
    "-mno-red-zone", "-Wall", "-Wextra", "-Werror", "-Iguest",
]


def checked(*args):
    return subprocess.run(args, cwd=ROOT, check=True)


def fixtures(directory):
    clang = os.environ.get("CLANG", "clang")
    linker = os.environ.get("GUEST_ELF_LINK", "ld.lld")
    runtime, jump = directory / "runtime.o", directory / "jump.o"
    checked(clang, *FLAGS, "-c", "guest/native_user.c", "-o", str(runtime))
    checked(clang, FLAGS[0], "-c", "guest/native_jump.S", "-o", str(jump))
    cases = [
        (0, "ok", b"A\x00\t\xff\n", 42, "exit", "first A?\t?\n last\n"),
        (1, "fault", b"B", 0, "fault", "first B last\n"),
        (2, "timeout", b"C", 0, "timeout", "first C last\n"),
        (3, "memory", b"D", 0, "out-of-memory", "first D last\n"),
        (4, "quiet", b"", 0, "exit", ""),
        (0, "again", b"eidolon> ", 42, "exit", "first eidolon>  last\n"),
    ]
    rows, expected = [], []
    for i, (mode, name, data, status, reason, console) in enumerate(cases):
        obj, elf, payload = directory / f"{name}.o", directory / f"{name}.elf", directory / f"{name}.in"
        checked(clang, *FLAGS, f"-DCASE_MODE={mode}", "-c", "tests/fixtures/stored_batch.c", "-o", str(obj))
        checked(linker, "-T", "guest/native_user.ld", "--build-id=none", "--no-undefined",
                "-z", "max-page-size=4096", str(obj), str(runtime), str(jump), "-o", str(elf))
        payload.write_bytes(data)
        rows.append({"name": name, "elf": elf.name, "input": payload.name,
                     "time_ms": 500 if reason == "timeout" else 4000,
                     "memory_bytes": 4096 if reason == "out-of-memory" else 1048576})
        expected.append({"name": name, "console": console, "status": status, "reason": reason, "receipt": i + 1})
    manifest = directory / "batch.json"
    manifest.write_text(json.dumps(rows), encoding="utf-8")
    return manifest, expected


def cli(args, manifest, sector):
    return [sys.executable, "tools/check_guest_stored_batch.py", str(manifest),
            "--machine", args.machine, "--build-dir", str(args.build_dir.resolve()), "--sector", str(sector),
            "--replay"]


def cross_image_run(args, manifest, expected):
    rows = json.loads(manifest.read_text(encoding="utf-8"))
    row = rows[-1]
    result = expected[-1]
    for i in range(len(rows), 34):
        name = f"reuse-{i}"
        rows.append(dict(row, name=name))
        expected.append(dict(result, name=name, receipt=(i % 32) + 1))
    rollover = manifest.with_name("rollover.json")
    rollover.write_text(json.dumps(rows), encoding="utf-8")
    observed = json.loads(subprocess.check_output(cli(args, rollover, 512), cwd=ROOT))
    if observed != expected:
        first = next((i for i, pair in enumerate(zip(observed, expected)) if pair[0] != pair[1]), None)
        raise RuntimeError(f"batch rollover: first difference at {first}; observed {len(observed)} results")
    print("Q35 512: 34 ordered cases across two boot-local receipt rings PASS", flush=True)


def refusal(args, manifest):
    row = json.loads(manifest.read_text(encoding="utf-8"))[0]
    (manifest.parent / "invalid.elf").write_bytes(b"not an ELF")
    refused = manifest.with_name("refused.json")
    refused.write_text(json.dumps([dict(row, elf="invalid.elf")]), encoding="utf-8")
    result = subprocess.run(cli(args, refused, 4096), cwd=ROOT, capture_output=True)
    if (result.returncode != 1 or result.stdout or
            b"native launch refused: b'reason=unsupported-layout'" not in result.stderr):
        raise RuntimeError(f"invalid ELF did not fail as an admission refusal: {result!r}")
    print("Q35 4096: admission refusal failed the batch without fabricating a program result PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="eidolon-j3-fixtures-") as tmp:
        manifest, expected = fixtures(Path(tmp))
        for sector in (512, 4096):
            output = subprocess.check_output(cli(args, manifest, sector), cwd=ROOT)
            observed = json.loads(output)
            if observed != expected:
                raise RuntimeError(f"{sector}-byte sectors: expected {expected!r}, observed {observed!r}")
            print(f"Q35 {sector}: console order and separate exit, fault, timeout and OOM receipts, each recorded and replayed exactly PASS", flush=True)
        cross_image_run(args, manifest, expected)
        refusal(args, manifest)


if __name__ == "__main__":
    main()
