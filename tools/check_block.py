#!/usr/bin/env python3
"""Run the M3 fixture-only block path on separate AHCI/modern VirtIO disks."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from check_boot import firmware, OK

READY = rb"^EIDOLON_BLOCK_READY sectors=0000000000000800 features=([0-9a-f]{4}) queue=0008\r?\n"
DONE = rb"^EIDOLON_BLOCK_DONE operation=([a-z-]+) submitted=([0-9a-f]{4}) completed=([0-9a-f]{4})\r?\n"
FAILED = rb"^EIDOLON_BLOCK_FAIL reason=([a-z-]+)[^\n]*\n"
SECTOR = 512
TEST_SECTOR = 8
TAG = b"EIDOLON_M3_SCRATCH_V1"
DIGEST = lambda buf: hashlib.sha256(buf).hexdigest()


def fixture(valid=True):
    data = bytearray(SECTOR * 2048)
    tag = TAG if valid else b"NOT_A_TEST_FIXTURE"
    data[:len(tag)] = tag
    # Host-seeded guards catch a misaddressed write in either direction.
    for sector, seed in ((7, 0x21), (9, 0xc6), (2047, 0x6b)):
        data[sector * SECTOR:(sector + 1) * SECTOR] = bytes((seed + i * 11) & 255 for i in range(SECTOR))
    return bytes(data)


def verify_bytes(image, expected):
    observed = image.read_bytes()
    if observed != expected:
        raise RuntimeError(f"{image.name}: backing bytes differ from expected; "
                           f"got {DIGEST(observed)}, expected {DIGEST(expected)}")
    return DIGEST(observed)


def run(args, code, variables, name, variant, image, readonly, operation, requests,
        expect_missing=False, slot=0x06, interrupt_at=None, expect_failure=None, inject_config=None):
    with tempfile.TemporaryDirectory(prefix="eidolon-m3-boot-") as d:
        temp = Path(d)
        esp = temp / "esp"
        boot = esp / "EFI" / "BOOT"
        boot.mkdir(parents=True)
        shutil.copyfile(args.build_dir / variant / "BOOTX64.EFI", boot / "BOOTX64.EFI")
        vars_image = temp / "OVMF_VARS.fd"
        shutil.copyfile(variables, vars_image)
        serial = temp / "serial.txt"
        err = temp / "stderr.txt"
        qemu = [
            args.qemu, "-machine", args.machine, "-accel", "tcg",
            "-cpu", "qemu64", "-smp", "1", "-m", "512",
            "-nodefaults", "-display", "none", "-monitor", "none", "-nic", "none",
            "-serial", f"file:{serial}",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={vars_image}",
            "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{esp}",
            "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1",
        ]
        if image is not None:
            flag = "on" if readonly else "off"
            policy = ",rerror=report,werror=report" if inject_config else ""
            source = f"blkdebug:{inject_config}:{image}" if inject_config else str(image)
            qemu += ["-drive", f"if=none,id=state,format=raw,readonly={flag},cache=writeback{policy},file={source}",
                     "-device", f"virtio-blk-pci,drive=state,disable-legacy=on,bus=pcie.0,addr=0x{slot:02x}"]

        process = None
        payload = b""
        try:
            with err.open("wb") as stderr:
                process = subprocess.Popen(qemu, stdin=subprocess.DEVNULL,
                                           stdout=subprocess.DEVNULL, stderr=stderr)
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    if serial.exists():
                        payload = serial.read_bytes()
                    if (re.search(DONE, payload, re.MULTILINE) or
                            re.search(FAILED, payload, re.MULTILINE) or
                            (interrupt_at and interrupt_at in payload) or process.poll() is not None):
                        break
                    time.sleep(0.05)
        finally:
            if process is not None and process.poll() is None:
                if interrupt_at and interrupt_at in payload:
                    process.kill()
                else:
                    process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            if serial.exists():
                payload = serial.read_bytes()
            log = args.build_dir / "serial" / f"block-{name}.log"
            log.parent.mkdir(parents=True, exist_ok=True)
            log.write_bytes(payload)

        handoff = re.search(OK, payload, re.MULTILINE)
        ready = re.search(READY, payload, re.MULTILINE)
        done = re.search(DONE, payload, re.MULTILINE)
        failed = re.search(FAILED, payload, re.MULTILINE)

        def require(condition, message):
            if not condition:
                diagnostics = err.read_text(errors="replace")
                raise RuntimeError(f"{name}: {message}\nQEMU stderr: {diagnostics}\n"
                                   f"Serial: {payload[-4000:]!r}")

        require(handoff is not None and int(handoff.group(1), 16) == 1,
                "missing normal post-ExitBootServices handoff")
        if expect_missing:
            require(failed and failed.group(1) == b"no-fixture-device" and not ready and not done,
                    "lack of an eligible target should terminate before queue initialization")
            if image is not None:
                require(f"EIDOLON_CELL_SELECTED bdf=00:{slot:02x}.0".encode() in payload,
                        "wrong-slot target was not discovered")
            print(f"block-{name}: {failed.group(0).decode().strip()}")
            return
        require(b"EIDOLON_CELL_SELECTED bdf=00:06.0" in payload,
                "did not select the fixture block device at 00:06.0")
        if interrupt_at:
            require(ready and not done and not failed and interrupt_at in payload and
                    handoff.end() < ready.start() < payload.index(interrupt_at) and
                    process.returncode == -9, "missing interruption marker or hard stop")
            print(f"block-{name}: hard stop after {interrupt_at.decode().strip()}")
            return payload
        if expect_failure:
            require(ready and failed and not done and failed.group(1).decode() == expect_failure and
                    handoff.end() < ready.start() < failed.start(), "wrong injected error outcome")
            print(f"block-{name}: {failed.group(0).decode().strip()}")
            return payload
        require(ready and done and not failed and handoff.end() < ready.start() < done.start(),
                "queue bring-up or request sequence failed")
        features = int(ready.group(1), 16)
        require(not features & ~0x220 and bool(features & 0x20) == readonly and
                (readonly or bool(features & 0x200)), "negotiated feature subset mismatch")
        require(done.group(1).decode() == operation and
                tuple(int(field, 16) for field in done.groups()[1:]) in
                [(n, n) for n in (requests if isinstance(requests, tuple) else (requests,))],
                "unexpected operation or queue request count")
        print(f"block-{name}: {ready.group(0).decode().strip()}")
        print(f"block-{name}: {done.group(0).decode().strip()}")
        return payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--timeout", type=float, default=25)
    args = parser.parse_args()
    try:
        code, variables = firmware()
        with tempfile.TemporaryDirectory(prefix="eidolon-m3-fixtures-") as d:
            temp = Path(d)
            original = fixture()
            changed = bytearray(original)
            changed[TEST_SECTOR * SECTOR:(TEST_SECTOR + 1) * SECTOR] = bytes(
                (0x5a + i * 17) & 255 for i in range(SECTOR))
            io = temp / "io.raw"
            io.write_bytes(original)
            run(args, code, variables, "write", "io", io, False, "write-flush-read", 13)
            print(f"block-write: exact backing comparison (only LBA 8 changed) SHA-256 {verify_bytes(io, changed)}")
            run(args, code, variables, "reopen", "io-reopen", io, True, "reopen-read", 2)
            print(f"block-reopen: same raw image retained bytes SHA-256 {verify_bytes(io, changed)}")

            readonly = temp / "readonly.raw"
            readonly.write_bytes(original)
            run(args, code, variables, "readonly", "io", readonly, True, "readonly-refused", 2)
            print(f"block-readonly: whole image unchanged SHA-256 {verify_bytes(readonly, original)}")

            wrong_label = temp / "wrong-label.raw"
            wrong = fixture(False)
            wrong_label.write_bytes(wrong)
            run(args, code, variables, "wrong-label", "io", wrong_label, False, "reject-label", 1)
            print(f"block-wrong-label: whole image unchanged SHA-256 {verify_bytes(wrong_label, wrong)}")

            wrong_slot = temp / "wrong-slot.raw"
            wrong_slot.write_bytes(original)
            run(args, code, variables, "wrong-slot", "io", wrong_slot, False, "", 0,
                expect_missing=True, slot=0x03)
            print(f"block-wrong-slot: whole image unchanged SHA-256 {verify_bytes(wrong_slot, original)}")

            run(args, code, variables, "absent", "io", None, False, "", 0, expect_missing=True)
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
