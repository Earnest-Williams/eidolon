#!/usr/bin/env python3
"""Prove that loss of a commit acknowledgement never duplicates a file mutation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace

from check_boot import firmware
from check_guest_broker_files import current
from check_guest_broker_multi import A, B, PROMPT, scope0
from check_guest_worker import boot
from check_trial import require
from inspect_efs import export
from mkefs import build_image


def exercise(args, code, variables, sector, published):
    def profile(selector):
        return SimpleNamespace(**vars(args), selector=selector, prompt=PROMPT)

    def check(serial, line, result):
        return serial.command(line, PROMPT, result.encode() + b"\r\n")

    with tempfile.TemporaryDirectory(prefix=f"eid63-{sector}-") as d:
        root = Path(d)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {A: b"A:", B: b"B:"}, ["/system"]))
        phase = "late" if published else "early"
        fixture = "guest-broker-flush" if published else "guest-broker-prepare-flush"
        with boot(profile(fixture), code, variables, root / "live",
                  disk, sector, f"m63-{sector}-{phase}-live") as serial:
            check(serial, "fresh", "ok 0 " + scope0())
            check(serial, "open journal", "ok 1")
            reply = check(serial, "append 7 alpha", "retry 0")
            fault = b"publication-ack-lost" if published else b"prepare-flush-failed"
            require(fault in reply and b"PUBLICATION_UNKNOWN" in reply,
                    "test did not reach the configured publication failure")
            reply = check(serial, "query 7", "storage 0")
            require(b"recovery-flush-failed" in reply, "test did not reach the failed recovery fence")
            check(serial, "query 7", "ok 7" if published else "absent 0")
            before_gen, _ = current(disk)
            require(before_gen == (2 if published else 1), "wrong fenced generation")
            check(serial, "stat", "stale 0")
            check(serial, "open journal", "ok 2")
            check(serial, "append 7 alpha", "ok 7")
            check(serial, "append 7 wrong", "conflict 0")
            check(serial, "read", "ok 7 413a616c706861")
            serial.command(":quit", b"EIDOLON_BROKER_DONE")

        baseline = disk.read_bytes()
        with boot(profile("guest-broker-multi"), code, variables, root / "cold",
                  disk, sector, f"m63-{sector}-{phase}-cold") as serial:
            check(serial, "resume " + scope0(), "ok 0 " + scope0())
            check(serial, "query 7", "ok 7")
            check(serial, "open journal", "ok 1")
            check(serial, "append 7 alpha", "ok 7")
            serial.command(":quit", b"EIDOLON_BROKER_DONE")
        require(disk.read_bytes() == baseline, "cold replay modified backing disk")
        generation, files = current(disk)
        require(generation == 2, "more than one generation was published")
        with disk.open("rb") as image:
            dest = root / "journal"
            export(image, files[A], dest)
            require(dest.read_bytes() == b"A:alpha", "journal mismatch")
        event = "lost durable acknowledgement" if published else "failed prepare flush"
        print(f"Q35 broker recovery {sector}: {event}, failed recovery fence, "
              "fenced receipt resolution, stale old handle, exactly once warm and cold PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for result in [pool.submit(exercise, args, code, variables, size, published)
                       for size in (512, 4096) for published in (False, True)]:
            result.result()


if __name__ == "__main__":
    main()
