#!/usr/bin/env python3
"""Boot from protected EFI media and verify protected NVMe publication fails."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import select
import time
import tempfile

from check_guest_native_broker_fs import (
    PROMPT, TOP, boot, build_image, current, export, firmware, profile, require,
)

from mkefs import BLOCK, crc

LEDGER = "/system/native-fs-receipts"


def qmp_modes(path):
    # Open RDWR to avoid waiting for another endpoint when QEMU exits.
    flags = os.O_RDWR | os.O_NONBLOCK
    with open(os.open(str(path) + ".in", flags), "wb", buffering=0) as tx, \
         open(os.open(str(path) + ".out", flags), "rb", buffering=0) as rx:
        pending = bytearray()

        def response():
            deadline = time.monotonic() + 5
            while b"\n" not in pending:
                left = deadline - time.monotonic()
                require(left > 0 and select.select([rx], [], [], left)[0], "QMP response timeout")
                pending.extend(rx.read(65536) or b"")
            line, _, rest = pending.partition(b"\n")
            pending[:] = rest
            return json.loads(line)

        def request(command):
            tx.write(json.dumps({"execute": command}).encode() + b"\n")
            while True:
                obj = response()
                if "event" not in obj:
                    require("return" in obj, f"QMP {command} failed: {obj}")
                    return obj["return"]

        require("QMP" in response(), "QMP greeting missing")
        request("qmp_capabilities")
        devices = {d["device"]: d["inserted"]["ro"] for d in request("query-block")
                   if "inserted" in d}
        require("esp" in devices and "state" in devices, repr(devices))
        return devices["esp"], devices["state"]


def stage(s, value):
    s.command("eid", PROMPT, b"SOURCE CPL3")
    s.command(f'fs.begin(); fs.write("start","{value}"); fs.seal()', PROMPT)
    s.command(":quit", TOP, b"DRAFT_READY")


def read(s, value):
    s.command("eid", PROMPT, b"SOURCE CPL3")
    s.command('print(fs.read("start"))', PROMPT, value + b"\r\n")
    s.command(":quit", TOP, b"no sealed draft")


def receipt(s, verb, ident, result, generation):
    return s.command(f"{verb} {ident}", TOP,
                     f"EIDOLON_NATIVE_FS_{result} id={ident:016x} generation={generation:04x}".encode())


def inspect(disk, root, generation, expected, ids):
    got, files = current(disk)
    require(got == generation, f"generation {got} != {generation}")
    with disk.open("rb") as stream:
        for key, name in (("/work/start", "data"), (LEDGER, "ledger")):
            export(stream, files[key], root / name)
    require((root / "data").read_bytes() == expected, "unexpected durable payload")
    ledger = (root / "ledger").read_bytes()
    require(ledger[:8] == b"EIDNFS2\0" and len(ledger) == 8 + 56 * len(ids), "unexpected receipt count")
    require([int.from_bytes(ledger[i:i+8], "little") for i in range(8, len(ledger), 56)] == ids,
            "unexpected receipt IDs")


def run(args, code, variables, sector):
    prod = profile(args, "guest-native-source")
    with tempfile.TemporaryDirectory(prefix=f"eid95-ro-{sector}-") as tmp:
        root = Path(tmp)
        prod.qmp_pipe = True
        prod.protect_esp = True
        disk = root / "nvme.raw"
        disk.write_bytes(build_image(224, {"/work/start": b"initial"}, ["/system"]))
        print(f"M95 {sector}: booting protected ESP with a writable NVMe control", flush=True)
        with boot(prod, code, variables, root/"seed", disk, sector, f"m95-{sector}-ro-seed") as s:
            require(qmp_modes(root/"seed"/"qmp") == (True, False), "wrong control media modes")
            stage(s, "committed")
            s.command("commit 71", TOP, b"PUBLISHED generation=0002")
        control = root/"seed-audit"
        control.mkdir()
        inspect(disk, control, 2, b"committed", [71])
        baseline = hashlib.sha256(disk.read_bytes()).digest()
        prod.protect_state = True
        print(f"M95 {sector}: booting with both media QMP-verified read-only", flush=True)
        with boot(prod, code, variables, root/"protected", disk, sector, f"m95-{sector}-ro-protected") as s:
            require(qmp_modes(root/"protected"/"qmp") == (True, True), "misconfigured protected media")
            read(s, b"committed")
            receipt(s, "receipt", 71, "RECEIPT", 2)
            stage(s, "would-be-write")
            out = s.command("commit 73", TOP)
            require(b"EIDOLON_NVME_COMMAND_ERROR opcode=01" in out and
                    b"EIDOLON_GUEST_PUBLISHED" not in out and
                    (b"EIDOLON_NATIVE_FS_NOT_PUBLISHED" in out or b"EIDOLON_NATIVE_FS_QUERY_REQUIRED" in out),
                    f"new protected commit was not refused: {out!r}")
            print(f"M95 {sector}: protected commit outcome: " +
                  next(line for line in out.decode(errors="replace").splitlines()
                       if "EIDOLON_NATIVE_FS_" in line), flush=True)
        require(hashlib.sha256(disk.read_bytes()).digest() == baseline, "protected commit changed raw disk")
        with boot(prod, code, variables, root/"cold", disk, sector, f"m95-{sector}-ro-cold") as s:
            require(qmp_modes(root/"cold"/"qmp") == (True, True), "misconfigured cold media")
            read(s, b"committed")
            receipt(s, "receipt", 71, "RECEIPT", 2)
            out = receipt(s, "receipt", 73, "UNRESOLVED", 0)
            require(b"state=unknown" in out, "unresolved receipt did not report state=unknown")
            s.command("generation", TOP, b"generation 0002")
        require(hashlib.sha256(disk.read_bytes()).digest() == baseline, "protected cold boot changed raw disk")
        print(f"M95 {sector}: protected disk unchanged, SHA-256 {baseline.hex()}", flush=True)
        prod.protect_state = False
        print(f"M95 {sector}: restoring writability on the same namespace", flush=True)
        with boot(prod, code, variables, root/"writable", disk, sector, f"m95-{sector}-ro-writable") as s:
            require(qmp_modes(root/"writable"/"qmp") == (True, False), "misconfigured writable media")
            out = receipt(s, "receipt", 73, "UNRESOLVED", 0)
            require(b"state=unknown" in out, "unresolved receipt did not report state=unknown")
            stage(s, "would-be-write")
            s.command("commit 73", TOP, b"PUBLISHED generation=0003")
        after = root/"write-audit"
        after.mkdir()
        inspect(disk, after, 3, b"would-be-write", [71, 73])
        # QEMU's read-only backing alone is not advertised to the guest as
        # NVMe namespace write protection. Exercise the null-flush path
        # with an EidolonFS policy-read-only mount on a writable backing.
        policy_disk = root / "policy-read-only.raw"
        policy_image = bytearray(build_image(224, {"/work/start": b"policy"}))
        policy_image[48:56] = (1).to_bytes(8, "little")  # rocompat
        policy_image[BLOCK-4:BLOCK] = crc(policy_image[:BLOCK-4]).to_bytes(4, "little")
        policy_disk.write_bytes(policy_image)
        with boot(prod, code, variables, root/"policy", policy_disk, sector, f"m95-{sector}-ro-policy") as s:
            require(qmp_modes(root/"policy"/"qmp") == (True, False), "wrong policy control media modes")
            for mode in ("nvme", "nvme-reset"):
                s.command(f"crash test {mode}", TOP, b"crash test refused: writable NVMe required")
            read(s, b"policy")
            s.command("generation", TOP, b"generation 0001")
        require(policy_disk.read_bytes() == policy_image, "policy-read-only test changed raw disk")
    print(f"M95 {sector}: protected EFI boot, NVMe publication refused, cold receipt and writable control PASS",
          flush=True)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(2) as pool:
        for job in [pool.submit(run, args, code, variables, sector) for sector in (512, 4096)]:
            job.result()
