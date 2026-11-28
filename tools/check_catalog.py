#!/usr/bin/env python3
"""Test CPU-directed assembly and pinned, pre-load fallback on the same trial disk."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from assemble_catalog import BASELINE, SELECTOR, SPECIALIZED, assemble, decode, make, sha, store
from check_boot import firmware
from check_cpu import boot as discover_boot, validate, PROFILE, oracle
from check_trial import IMAGE, SPAN, STATE, TAG, config, health, journal, replace, require, run, sector_range

SECTOR = 512
HASWELL = "Haswell-v2"
MASKED = "Haswell-v2,-avx2"
NO_AES = "Haswell-v2,-aes"
BROADWELL = "Broadwell-v2"
IVY = "IvyBridge-v1"


def stage(out, baseline, specialized):
    raw = bytearray(2048 * SECTOR)
    raw[:len(TAG)] = TAG
    pairs = []
    for slot, (manifest, pe) in enumerate((baseline, specialized)):
        require(len(pe) <= SPAN * SECTOR and pe[:2] == b"MZ", "invalid PE fixture")
        digest = hashlib.sha256(pe).digest()
        require(digest.hex() == manifest["image_sha256"], "manifest / PE mismatch")
        require(bool(manifest["requires"]) == bool(slot), "wrong requirement class")
        offset = (IMAGE + slot * SPAN) * SECTOR
        raw[offset:offset + len(pe)] = pe
        generation = (7, 9)[slot]
        wire = struct.pack("<Q", generation) + b"EIDCAT01" + bytes([slot]) + bytes.fromhex(manifest["recipe_sha256"])
        state = wire.ljust(SECTOR, b"\0")
        raw[sector_range(STATE+slot)] = state
        pairs.append(digest + struct.pack("<Q", generation) + hashlib.sha256(state).digest())
    old, new = pairs
    require(old[:32] != new[:32], "specialization did not change the linked image")

    def initializer(pair):
        def array(data):
            return "{" + ",".join(f"0x{x:02x}" for x in data) + "}"
        return "    {" + array(pair[:32]) + f", UINT64_C({struct.unpack_from('<Q', pair, 32)[0]}), " + array(pair[40:]) + "},"
    pins = "/* Generated pins for this disposable two-slot catalog. */\nstatic const struct trial_pair catalog_pins[2] = {\n"
    pins += "\n".join(initializer(pair) for pair in pairs) + "\n};\n"
    store(out / "catalog_pins.h", pins.encode("ascii"))
    return replace(raw, config(0, (len(baseline[1]), len(specialized[1]))),
                   journal(1, 0, 0, old), journal(2, 1, 1, old, new)), pairs


def audit_pe(args, out, role):
    path = out / role / "BOOTX64.EFI"
    decoded = subprocess.check_output([args.objdump, "-d", "--no-show-raw-insn", str(path)], text=True)
    if role == SPECIALIZED:
        require(re.search(r"\bvpxor\s+[^\n]*%ymm0", decoded), "AVX2 routine not linked into specialized PE")
    else:
        require(not re.search(r"^\s*[\da-f]+:\s+(?:v[a-z][a-z0-9]*|xsetbv)\b", decoded, re.M),
                f"vector instruction or state programming leaked into {role}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--objdump", default=os.environ.get("OBJDUMP", "objdump"))
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--timeout", type=float, default=35)
    args = parser.parse_args()
    code, variables = firmware()
    top = args.build_dir
    args.logs = top / "catalog-evidence"
    args.logs.mkdir(parents=True, exist_ok=True)
    root = top / "catalog-build"
    found = {}
    for name, model, has_avx2, aes in (
        ("haswell", HASWELL, True, 1), ("haswell-masked", MASKED, False, 1),
        ("haswell-no-aes", NO_AES, True, 0), ("broadwell", BROADWELL, True, 1),
        ("ivy", IVY, False, 1),
    ):
        print(discover_boot(args, ("inventory-" + name, "boot", model, has_avx2, None, None, None), code, variables),
              flush=True)
        trace = (args.logs / f"inventory-{name}.log").read_bytes()
        require(decode(trace)[1] == aes, f"{name}: AES did not independently toggle")
        found[name] = assemble(trace, root / name)
    baseline, specialized = found["haswell-masked"], found["haswell"]
    for a, b in (("haswell", "haswell-no-aes"), ("haswell", "broadwell"), ("haswell-masked", "ivy")):
        require(found[a] == found[b] and
                (root / a / "recipe.json").read_bytes() == (root / b / "recipe.json").read_bytes(),
                f"{a} / {b}: equivalent plans did not produce identical output")
    for a, role in (("haswell", SPECIALIZED), ("haswell-masked", BASELINE)):
        print(f"{a}: recipe={found[a][0]['recipe_sha256']} image={found[a][0]['image_sha256']}", flush=True)
        audit_pe(args, root / a, role)

    trial_root = root / "paired"
    pending, (old, new) = stage(trial_root, baseline, specialized)
    make(trial_root, SELECTOR)
    audit_pe(args, trial_root, SELECTOR)
    args.build_dir = trial_root
    with tempfile.TemporaryDirectory(prefix="eidolon-catalog-") as directory:
        work = Path(directory)
        path = work / "trial.raw"
        def vm(name, cpu, slot, attempt, selection, refusal=None):
            marker = refusal.encode() if refusal else None
            blob = run(args, code, variables, work, path, name, slot, (old, new)[slot], attempt,
                       selection, flags=(marker,) if marker else (), cpu=cpu, image=SELECTOR)
            loads = re.findall(rb"^EIDOLON_CATALOG_LOAD slot=([01])\r?$", blob, re.M)
            require(loads == [str(slot).encode()], f"{name}: unexpected pre-entry LoadImage decision")
            if marker:
                require(blob.index(marker) < blob.index(b"EIDOLON_CATALOG_LOAD"), f"{name}: refusal was late")
            if slot:
                verdict = validate(blob, True, True, True, b"ready")
                require(sha(oracle()) in verdict, "unexpected independent result")
                if attempt:
                    require(blob.index(b"EIDOLON_CPU_DISPATCH path=avx2") <
                            blob.index(b"EIDOLON_TRIAL_HEALTH_DURABLE"), "health was written before AVX2 proof")
            else:
                require(b"EIDOLON_CPU_DISPATCH" not in blob, f"{name}: specialized code ran in baseline")
            store(args.logs / f"{name}.log", blob)

        def disk_is(expected):
            require(path.read_bytes() == expected, "unexpected bytes changed in trial disk")
        candidate_refusal = "EIDOLON_CATALOG_REFUSE role=candidate reason=avx2"
        confirmed_refusal = "EIDOLON_CATALOG_REFUSE role=confirmed reason=avx2"
        path.write_bytes(pending)
        vm("pending-masked", MASKED, 0, 0, "CONFIRMED", candidate_refusal)
        disk_is(pending)
        vm("haswell-trial", HASWELL, 1, 1, "LAUNCH")
        healthy = replace(pending, journal(3, 1, 2, old, new), health(1, new))
        disk_is(healthy)
        # Same disposable raw disk; stale CPU assumptions must not promote.
        vm("spent-masked-reboot", MASKED, 0, 0, "CONFIRMED", candidate_refusal)
        disk_is(replace(healthy, journal(4, 1, 0, old)))

        # Counterfactual branch from the exact proved healthy disk state.
        path.write_bytes(healthy)
        vm("broadwell-promote", BROADWELL, 1, 0, "PROMOTED")
        promoted = replace(healthy, journal(4, 1, 0, new))
        disk_is(promoted)
        vm("ivy-recovery-after-promotion", IVY, 0, 0, "CONFIRMED", confirmed_refusal)
        disk_is(promoted)
        vm("haswell-confirmed-return", HASWELL, 1, 0, "CONFIRMED")
        disk_is(promoted)

        # Self-consistent journal/disk for a different PE is not the pinned candidate.
        replacement = make(top, "trial-new").read_bytes()
        require(len(replacement) <= SPAN * SECTOR and sha(replacement) != sha(specialized[1]),
                "test replacement is not a distinct valid-sized PE")
        offset = (IMAGE + SPAN) * SECTOR
        forged = bytearray(replace(pending, config(0, (len(baseline[1]), len(replacement))),
                                   journal(2, 1, 1, old, hashlib.sha256(replacement).digest() + new[32:])))
        forged[offset:offset + SPAN * SECTOR] = replacement.ljust(SPAN * SECTOR, b"\0")
        path.write_bytes(forged)
        vm("unpinned-image-refused", HASWELL, 0, 0, "CONFIRMED",
           "EIDOLON_CATALOG_REFUSE role=candidate reason=binding")
        disk_is(forged)
    print("catalog: same requirements produce identical recipes and PEs; trial, promotion and pre-load recovery PASS")


if __name__ == "__main__":
    main()
