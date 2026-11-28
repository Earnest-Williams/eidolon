#!/usr/bin/env python3
"""Extract the single canonical Eidolon v1 build recipe from a serial log."""
import argparse
import json
import re
from pathlib import Path
import sys

PREFIX = b"EIDOLON_BUILD_PLAN "
BASE = ("kernel-core-x64-v1", "pci-mech1-discovery-v1", "seed-uefi-x64-v1")
BLOCK = "virtio-blk-pci-modern-probe-v1"
PROFILE = "q35-x86_64-v1"
MAX_LOG = 8 * 1024 * 1024


def decode(log):
    records = re.findall(rb"^" + re.escape(PREFIX) + rb"([^\n]*)\n", log, re.M)
    if len(records) != 1 or sum(line.startswith(PREFIX) for line in log.split(b"\n")) != 1:
        raise ValueError("expected one complete build-plan record from one boot")
    wire = records[0].removesuffix(b"\r")
    if len(wire) > 512:
        raise ValueError("oversized build plan")
    plan = json.loads(wire.decode("ascii"))
    if (type(plan) is not dict or set(plan) != {"cells", "profile", "schema"}
            or type(plan["schema"]) is not int or plan["schema"] != 1
            or plan["profile"] != PROFILE or type(plan["cells"]) is not list
            or tuple(plan["cells"]) not in (BASE, BASE + (BLOCK,))):
        raise ValueError("unsupported build-plan schema, profile or cell set")
    if wire != json.dumps(plan, sort_keys=True, separators=(",", ":")).encode("ascii"):
        raise ValueError("noncanonical build plan")
    return wire, plan


def extract(log):
    wire, _ = decode(log)
    done = list(re.finditer(rb"^EIDOLON_PCI_DONE functions=[0-9a-f]{4} selected=[0-9a-f]{4}\r?\n", log, re.M))
    record = re.search(rb"^" + re.escape(PREFIX + wire) + rb"\r?\n", log, re.M)
    if not record or len(done) != 1 or done[0].start() < record.end():
        raise ValueError("expected one completed PCI scan after the build plan")
    return wire


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("serial", type=Path)
    args = p.parse_args()
    try:
        with args.serial.open("rb") as stream:
            log = stream.read(MAX_LOG + 1)
        if len(log) > MAX_LOG:
            raise ValueError("serial log exceeds 8 MiB")
        sys.stdout.buffer.write(extract(log) + b"\n")
    except (OSError, ValueError) as error:
        p.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
