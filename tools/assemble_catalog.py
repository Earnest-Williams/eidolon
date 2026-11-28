#!/usr/bin/env python3
"""Resolve an observed Eidolon boot into one of two audited trial-fixture builds."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from build_plan import BASE, BLOCK, MAX_LOG, extract
from check_boot import OK
from check_cpu import PROFILE, record

BASELINE = "trial-old"
SPECIALIZED = "catalog-avx2"
SELECTOR = "catalog-selector"


def canonical(obj):
    return (json.dumps(obj, sort_keys=True, separators=(",", ":")) + "\n").encode("ascii")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def decode(log):
    device_wire = extract(log)
    devices = json.loads(device_wire)
    if tuple(devices["cells"]) != BASE + (BLOCK,):
        raise ValueError("catalog trial fixture requires a modern VirtIO block cell")
    handoff, cpu = record(OK, log), record(PROFILE, log)
    if not handoff.end() <= cpu.start() < log.index(b"EIDOLON_BUILD_PLAN "):
        raise ValueError("CPU inventory is not part of the same completed boot")
    leaf, xsave, avx, avx2, state, aes = (int(value, 16) for value in cpu.groups())
    if (avx2 and leaf < 7) or (leaf < 13 and state) or (not xsave and state):
        raise ValueError("inconsistent CPUID record")
    enabled = leaf >= 13 and xsave and avx and avx2 and state & 6 == 6
    plan = {
        "schema": 1,
        "hardware": devices,
        "component": "early-xor-avx2-v1" if enabled else "baseline-x64-v1",
        "requires": ["avx", "avx2", "xsave", "xstate-xmm", "xstate-ymm"] if enabled else [],
    }
    return plan, aes


def make(out, target):
    path = out / target / "BOOTX64.EFI"
    args = [os.environ.get("MAKE", "make"), "--no-print-directory", f"OUT={out}", str(path)]
    run = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if run.returncode:
        raise RuntimeError(run.stdout.decode(errors="replace"))
    return path


def store(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def assemble(log, out):
    plan, _ = decode(log)
    wire = canonical(plan)
    target = SPECIALIZED if plan["requires"] else BASELINE
    path = make(out, target)
    image = path.read_bytes()
    manifest = {"schema": 1, "recipe_sha256": sha(wire), "image_sha256": sha(image),
                "requires": plan["requires"], "target": target}
    store(out / "recipe.json", wire)
    store(out / "manifest.json", canonical(manifest))
    return manifest, image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("serial", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    with args.serial.open("rb") as f:
        log = f.read(MAX_LOG + 1)
    if len(log) > MAX_LOG:
        parser.error("serial log exceeds 8 MiB")
    try:
        meta, _ = assemble(log, args.out)
    except (OSError, ValueError, RuntimeError) as exc:
        parser.exit(1, f"{exc}\n")
    print(canonical(meta).decode().strip())


if __name__ == "__main__":
    main()
