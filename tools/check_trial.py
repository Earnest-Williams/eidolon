#!/usr/bin/env python3
"""Validate paired trial/fallback on the same disposable Q35/OVMF disk."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time

from check_boot import firmware, OK
from check_block import SECTOR
from check_txn import crc32c, replace, sector_range

TAG = b"EIDOLON_M5_BOOT_TRIAL"
JOURNAL, HEALTH, STATE, IMAGE, SPAN = 32, 34, 40, 64, 128
RUN = re.compile(rb"^EIDOLON_TRIAL_RUNNING build=([0-9a-f]{2}) image-sha256=([0-9a-f]{64}) "
                 rb"generation=([0-9a-f]{16}) state-sha256=([0-9a-f]{64}) attempt=([0-9a-f]{16})\r?$", re.M)
BAD = re.compile(rb"EIDOLON_(?:TRIAL_SELECTOR_FAIL|TRIAL_KERNEL_FAIL|BOOT_FAIL|BLOCK_FAIL|HANDOFF_FAIL)")
CUT = b"EIDOLON_TRIAL_BEFORE_HEALTH"
DONE = b"EIDOLON_BLOCK_DONE operation=trial"
DURABLE = b"EIDOLON_TRIAL_HEALTH_DURABLE"


def require(predicate, why):
    if not predicate:
        raise RuntimeError(why)


def record(payload):
    body = payload.ljust(508, b"\0")
    return body + struct.pack("<I", crc32c(body))


def journal(seq, attempt, phase, confirmed, candidate=b"\0"*72):
    return (JOURNAL + seq % 2, record(struct.pack("<8sQQQ", b"EIDM5J01", seq, attempt, phase)
                                     + confirmed + candidate))


def health(attempt, pair):
    return (HEALTH, record(struct.pack("<8sQ", b"EIDM5H01", attempt) + pair))


def config(cut, lengths):
    return (1, struct.pack("<B7xII", cut, *lengths).ljust(SECTOR, b"\0"))


def raw_disk(build):
    raw = bytearray(2048 * SECTOR)
    raw[:len(TAG)] = TAG
    identities = []
    lengths = []
    for slot, name in enumerate(("trial-old", "trial-new")):
        pe = (build / name / "BOOTX64.EFI").read_bytes()
        require(len(pe) <= SPAN*SECTOR, "trial PE binary too large")
        lengths.append(len(pe))
        start = (IMAGE+slot*SPAN)*SECTOR
        raw[start:start+len(pe)] = pe
        generation = (7, 9)[slot]
        state = struct.pack("<Q", generation) + bytes((i*19 + generation) & 255 for i in range(504))
        raw[sector_range(STATE+slot)] = state
        identities.append(hashlib.sha256(pe).digest() + struct.pack("<Q", generation) + hashlib.sha256(state).digest())
    require(identities[0][:32] != identities[1][:32], "kernel binaries not distinct")
    return replace(raw, config(0, lengths), journal(1, 0, 0, identities[0])), identities, lengths


def run(args, code, variables, temp, path, name, slot, pair, attempt, selector, *,
        cut=False, injection=None, flags=(), cpu="qemu64", image="trial-selector",
        readonly=False):
    session = temp / name
    boot = session / "esp" / "EFI" / "BOOT"
    boot.mkdir(parents=True)
    shutil.copyfile(args.build_dir / image / "BOOTX64.EFI", boot / "BOOTX64.EFI")
    vars_image = session / "OVMF_VARS.fd"
    shutil.copyfile(variables, vars_image)
    log = session / "serial.log"
    error = session / "qemu.err"
    source = f"blkdebug:{injection}:{path}" if injection else str(path)
    qemu = [
        args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", cpu, "-smp", "1",
        "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none", "-nic", "none",
        "-serial", f"file:{log}", "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
        "-drive", f"if=pflash,format=raw,unit=1,file={vars_image}",
        "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{session / 'esp'}",
        "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1",
        "-drive", f"if=none,id=state,format=raw,cache=writeback,werror=report,rerror=report,"
                  f"readonly={'on' if readonly else 'off'},file={source}",
        "-device", "virtio-blk-pci,drive=state,disable-legacy=on,bootindex=2,bus=pcie.0,addr=0x06",
    ]
    payload = b""
    marker = CUT if cut else DONE
    with error.open("wb") as stderr:
        p = subprocess.Popen(qemu, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=stderr)
        try:
            end = time.monotonic() + args.timeout
            while time.monotonic() < end:
                payload = log.read_bytes() if log.exists() else b""
                if p.poll() is not None or BAD.search(payload) or marker in payload:
                    break
                time.sleep(0.05)
        finally:
            if p.poll() is None:
                if cut and marker in payload:
                    p.kill()
                else:
                    p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
            payload = log.read_bytes() if log.exists() else b""
    dst = args.build_dir / "serial" / f"trial-{name}.log"
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(payload)
    handoff = re.search(OK, payload, re.M)
    matches = list(RUN.finditer(payload))
    expectation = (f"{slot+1:02x}".encode(), pair[:32].hex().encode(),
                   f"{struct.unpack_from('<Q', pair, 32)[0]:016x}".encode(),
                   pair[40:].hex().encode(), f"{attempt:016x}".encode())
    decision = f"EIDOLON_TRIAL_{selector}".encode()
    require(not BAD.search(payload) and marker in payload and handoff and len(matches) == 1
            and matches[0].groups() == expectation and payload.count(decision) == 1
            and payload.index(decision) < handoff.start() < matches[0].start()
            and all(flag in payload for flag in flags)
            and (DURABLE in payload) == bool(attempt and not cut)
            and (not cut or (p.returncode == -9 and DONE not in payload)),
            f"{name}: wrong selector or post-EBS kernel outcome\n{error.read_text(errors='replace')}\n"
            f"{payload[-5000:]!r}")
    print(f"trial-{name}: {selector.lower()} " + matches[0].group(0).decode().strip(), flush=True)
    return payload


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--timeout", type=float, default=20)
    args = p.parse_args()
    code, variables = firmware()
    base, (old, new), lengths = raw_disk(args.build_dir)
    with tempfile.TemporaryDirectory(prefix="eidolon-m5-") as work:
        temp = Path(work)
        disk = temp / "trial.raw"

        def boot(name, slot, attempt, result, **kwargs):
            run(args, code, variables, temp, disk, name, slot, (old, new)[slot], attempt, result, **kwargs)

        def check(expected):
            require(disk.read_bytes() == expected, "unexpected fixture bytes changed")

        disk.write_bytes(base)
        boot("initial", 0, 0, "CONFIRMED")
        check(base)

        pending = replace(base, config(1, lengths), journal(2, 1, 1, old, new))
        disk.write_bytes(pending)
        boot("cut", 1, 1, "LAUNCH", cut=True)
        spent = replace(pending, journal(3, 1, 2, old, new))
        check(spent)
        boot("reopen-after-cut", 0, 0, "CONFIRMED")
        reset = replace(spent, journal(4, 1, 0, old))
        check(reset)

        # Stage again with a valid health record for the same candidate's prior attempt.
        again = replace(reset, journal(5, 2, 1, old, new), health(1, new))
        disk.write_bytes(again)
        boot("stale-health-cut", 1, 2, "LAUNCH", cut=True)
        stale_spent = replace(again, journal(6, 2, 2, old, new))
        check(stale_spent)
        boot("stale-health-reopen", 0, 0, "CONFIRMED")
        check(replace(stale_spent, journal(7, 2, 0, old)))

        # Simulate a flush error after the consume sector write. Even where the
        # failed write is visible after restart, the candidate must not run.
        fault = temp / "flush-error.conf"
        fault.write_text('[inject-error]\nevent = "flush_to_disk"\nerrno = "5"\nonce = "on"\n')
        pending = replace(base, journal(2, 1, 1, old, new))
        disk.write_bytes(pending)
        boot("failed-consume", 0, 0, "CONFIRMED", injection=fault,
             flags=(b"EIDOLON_TRIAL_COMMIT_FAILED reason=io",))
        after = disk.read_bytes()
        require(after in (pending, replace(pending, journal(3, 1, 2, old, new))),
                "consume fault wrote outside journal")
        # A read-only journal cannot record the consume either. The fallback
        # must be reported, not look like an ordinary confirmed boot.
        disk.write_bytes(pending)
        boot("readonly-consume", 0, 0, "CONFIRMED", readonly=True,
             flags=(b"EIDOLON_TRIAL_COMMIT_FAILED reason=readonly",))
        check(pending)
        disk.write_bytes(after)
        if after != pending:
            boot("failed-consume-reopen", 0, 0, "CONFIRMED")
            check(replace(after, journal(4, 1, 0, old)))

        # Independently validate that candidate corruption cannot boot or promote.
        bad_state = bytearray(pending)
        bad_state[STATE*SECTOR + SECTOR + 31] ^= 1
        disk.write_bytes(bad_state)
        boot("candidate-state-mismatch", 0, 0, "CONFIRMED")
        check(replace(bad_state, journal(3, 1, 2, old, new)))
        bad_pe = bytearray(pending)
        bad_pe[(IMAGE+SPAN)*SECTOR+223] ^= 1
        disk.write_bytes(bad_pe)
        boot("candidate-image-mismatch", 0, 0, "CONFIRMED")
        check(replace(bad_pe, journal(3, 1, 2, old, new)))

        bad_journal = bytearray(replace(pending, journal(3, 1, 2, old, new)))
        bad_journal[(JOURNAL+1)*SECTOR+32] ^= 1
        disk.write_bytes(bad_journal)
        boot("damaged-consume-no-rearm", 0, 0, "CONFIRMED",
             flags=(b"EIDOLON_TRIAL_JOURNAL_DEGRADED",))
        check(bad_journal)

        erased = replace(pending, (JOURNAL+1, b"\0"*SECTOR))
        disk.write_bytes(erased)
        boot("zeroed-consume-no-rearm", 0, 0, "CONFIRMED",
             flags=(b"EIDOLON_TRIAL_JOURNAL_DEGRADED",))
        check(erased)

        # A correct digest is not enough if firmware cannot load the image.
        invalid_image = b"x"*lengths[1]
        corrupted = bytearray(pending)
        offset = (IMAGE+SPAN)*SECTOR
        corrupted[offset:offset+len(invalid_image)] = invalid_image
        invalid_pair = hashlib.sha256(invalid_image).digest() + new[32:]
        corrupted = replace(corrupted, journal(2, 1, 1, old, invalid_pair))
        disk.write_bytes(corrupted)
        boot("invalid-pe-fallback", 0, 0, "CONFIRMED",
             flags=(b"EIDOLON_TRIAL_LOAD_REJECTED",))
        check(replace(corrupted, journal(3, 1, 2, old, invalid_pair)))

        disk.write_bytes(pending)
        boot("healthy-trial", 1, 1, "LAUNCH")
        healthy = replace(pending, journal(3, 1, 2, old, new), health(1, new))
        check(healthy)
        boot("promote", 1, 0, "PROMOTED")
        promoted = replace(healthy, journal(4, 1, 0, new))
        check(promoted)
        no_health = replace(promoted, (HEALTH, b"\0"*SECTOR))
        disk.write_bytes(no_health)
        boot("confirmed-new-without-health", 1, 0, "CONFIRMED")
        check(no_health)
        print("paired boot trial: all same-disk, identity and scope checks passed")


if __name__ == "__main__":
    main()
