#!/usr/bin/env python3
"""Verify the resident frame pool in a single-vCPU Q35 guest."""
import argparse
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_worker import boot
from check_trial import require
from mkefs import build_image

DONE = b"EIDOLON_FRAME_DONE two ring-3 tasks; modeled DMA retirement"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    args.selector = "guest-frame-pool"
    args.prompt = DONE
    code, variables = firmware()
    for sector in (512, 4096):
        with tempfile.TemporaryDirectory(prefix="eid77-") as tmp:
            root = Path(tmp)
            disk = root / "disk.raw"
            baseline = build_image(192, {"/system/keep": b"unchanged"})
            disk.write_bytes(baseline)
            with boot(args, code, variables, root / "vm", disk, sector,
                      f"m81-frame-pool-{sector}") as serial:
                log = bytes(serial.log)
                require(b"EIDOLON_FRAME_BUDGET" in log and
                        b"EIDOLON_FRAME_EXHAUSTED" in log and
                        b"EIDOLON_FRAME_RECLAIMED" in log and DONE in log,
                        "fixture did not complete all lifecycle stages")
                require(b"EIDOLON_FRAME_FAIL" not in log, "unexpected resident refusal")
                require(b"EIDOLON_FRAME_DELEGATION" in log, "delegation not verified")
                require(b"EIDOLON_FRAME_LOAN read-only input and separate output; revoked before reuse" in log,
                        "read-only loan not verified")
                require(b"EIDOLON_FRAME_SCALE 5120 firmware frames; protected recovery and scattered backing" in log,
                        "seed-backed scale and recovery not verified")
                require(b"EIDOLON_FRAME_EXACT_RECLAIM" in log, "exact lease reclaim not verified")
                require(b"EIDOLON_FRAME_BATCH_RECLAIM" in log, "batch lease reclaim not verified")
                require(b"EIDOLON_FRAME_CHILD_ADMISSION 100 allocator cycles; pressure refusal and scrubbed return" in log,
                        "child account admission and retirement not verified")
            require(disk.read_bytes() == baseline, "frame fixture changed the boot volume")
            print(f"Q35 {sector} B: flat and delegated reservations, atomic refusal, "
                  "scrubbed return, modeled DMA quarantine, read-only loan, 5120 firmware frames, protected recovery, 100 child allocator cycles, disk unchanged PASS", flush=True)


if __name__ == "__main__":
    main()
