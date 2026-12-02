#!/usr/bin/env python3
"""Exercise the Q35 NVMe reset path without replaying an interrupted write."""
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
from mkefs import build_image


def exercise(args, code, variables, sector, mode):
    def profile(selector):
        return SimpleNamespace(**vars(args), selector=selector, prompt=PROMPT)

    def check(serial, line, result):
        return serial.command(line, PROMPT, result.encode() + b"\r\n")

    published = mode in ("late", "gates")
    terminal = mode in ("offline", "volume", "pci")
    with tempfile.TemporaryDirectory(prefix=f"eid73-{sector}-{mode}-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {A: b"A:", B: b"B:"}, ["/system"]))
        tag = f"m73-{sector}-{mode}"
        with boot(profile(f"guest-nvme-reset-{mode}"), code, variables, root / "live",
                  disk, sector, tag + "-live") as serial:
            check(serial, "fresh", "ok 0 " + scope0())
            check(serial, "open journal", "ok 1")
            reply = check(serial, "append 7 alpha", "retry 0")
            phase = (b"publication-completion-withheld" if published
                     else b"prepare-completion-unobserved")
            require(phase in reply and b"NVME_UNCERTAIN" in reply
                    and b"PUBLICATION_UNKNOWN" in reply and b"NVME_RESET" not in reply,
                    "the interrupted append must return without an inline reset or replay")
            held = b"EIDOLON_NVME_FRAMES quarantined pages=5"
            blocked = b"EIDOLON_NVME_FRAMES blocked-before-reset"
            released = b"EIDOLON_NVME_FRAMES returned-after-disable pages=5"
            taken = b"EIDOLON_NVME_FRAMES take pages=5"
            require(held in reply and blocked in reply and released not in reply and taken not in reply,
                    "uncertain DMA frames were not retained")
            baseline = disk.read_bytes()
            if terminal:
                stage = ({"offline": "disable"}.get(mode, mode)).encode()
                reply = check(serial, "query 7", "storage 0")
                require(reply.count(b"EIDOLON_NVME_RESET begin") == 1 and
                        b"EIDOLON_NVME_RESET offline stage=" + stage in reply and
                        b"EIDOLON_NVME_RESET ready" not in reply, "reset did not fail closed")
                serial.command(":b", PROMPT, b"EIDOLON_BROKER_SELECTED B")
                reply = check(serial, "append 7 alpha", "storage 0")
                require(b"NVME_RESET" not in reply and b"BROKER_SWITCH" not in reply
                        and disk.read_bytes() == baseline,
                        "offline controller attempted reset or touched the disk again")
            else:
                if mode == "gates":
                    reply = check(serial, "query 7", "storage 0")
                    require(reply.count(b"EIDOLON_NVME_RESET begin") == 1
                            and b"EIDOLON_NVME_RESET ready" in reply
                            and b"post-reset-fence-refused" in reply
                            and b"BROKER_SWITCH" not in reply, "reset bypassed the mount fence")
                    serial.command(":b", PROMPT, b"EIDOLON_BROKER_SELECTED B")
                    reply = check(serial, "query 7", "storage 0")
                    require(b"post-reset-probe-refused" in reply
                            and b"NVME_RESET" not in reply and b"BROKER_SWITCH" not in reply,
                            "failed reprobe reopened storage or reset twice")
                    serial.command(":a", PROMPT, b"EIDOLON_BROKER_SELECTED A")
                reply = check(serial, "query 7", "ok 7" if published else "absent 0")
                require(b"BROKER_SWITCH" in reply, "broker epoch did not advance")
                if mode == "gates":
                    require(b"NVME_RESET" not in reply, "retry repeated a successful reset")
                else:
                    require(reply.count(b"EIDOLON_NVME_RESET begin") == 1
                            and b"EIDOLON_NVME_RESET ready" in reply, "reset did not complete")
                require(current(disk)[0] == (2 if published else 1)
                        and disk.read_bytes() == baseline,
                        "recovery silently published or replayed a mutation")
                check(serial, "stat", "stale 0")
                check(serial, "open journal", "ok 2")
                check(serial, "append 7 alpha", "ok 7")
                check(serial, "append 7 wrong", "conflict 0")
                check(serial, "read", "ok 7 413a616c706861")
            serial.command(":quit", b"EIDOLON_BROKER_DONE")
            events = bytes(serial.log)
            require(events.count(taken)==(1 if mode in ("offline","pci") else 2),
                    "NVMe frame provisioning did not follow reset lifecycle")
            require(events.count(released)==(0 if mode in ("offline","pci") else 1),
                    "unconfirmed disable released quarantined frames")
            if released in events:
                require(events.index(held)<events.index(blocked)<events.index(b"EIDOLON_NVME_RESET begin")<
                        events.index(released)<events.rindex(taken),
                        "NVMe buffer reuse occurred before confirmed disable")
            if mode=="volume":
                require(events.count(held)==2 and events.rindex(held)>events.rindex(taken),
                        "post-reset volume failure exposed replacement DMA frames")

        baseline = disk.read_bytes()
        with boot(profile("guest-broker-multi"), code, variables, root / "cold",
                  disk, sector, tag + "-cold") as serial:
            check(serial, "resume " + scope0(), "ok 0 " + scope0())
            check(serial, "query 7", "absent 0" if terminal else "ok 7")
            check(serial, "open journal", "ok 1")
            if terminal:
                check(serial, "read", "ok 2 413a")
            else:
                check(serial, "append 7 alpha", "ok 7")
                check(serial, "read", "ok 7 413a616c706861")
            serial.command(":quit", b"EIDOLON_BROKER_DONE")
        require(disk.read_bytes() == baseline, "cold verification modified the volume")
        require(current(disk)[0] == (1 if terminal else 2),
                "incorrect generation after cold reopen")
        print(f"Q35 NVMe {sector} B {mode}: leased DMA quarantine, reset/reconciliation and cold reopen PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        tasks = [pool.submit(exercise, args, code, variables, sector, mode)
                 for sector in (512, 4096)
                 for mode in ("early", "late", "offline", "gates", "volume", "pci")]
        for task in tasks:
            task.result()


if __name__ == "__main__":
    main()
