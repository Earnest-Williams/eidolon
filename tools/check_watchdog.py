#!/usr/bin/env python3
"""Observe device-caused paired rollback in one continuously running VM."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import select
import subprocess
import tempfile
import time

from check_boot import firmware, OK
from check_trial import BAD, DONE, DURABLE, RUN, raw_disk, journal, health, require, run
from check_txn import replace, sector_range


def monitor(args, code, template, name, selector, disk, directory, kind, present=True, inject=None):
    esp = directory / "esp"
    boot = esp / "EFI" / "BOOT"
    boot.mkdir(parents=True)
    shutil.copyfile(selector, boot / "BOOTX64.EFI")
    variables = directory / "vars.fd"
    shutil.copyfile(template, variables)
    serial = directory / "serial"
    stderr_path = directory / "stderr"
    drive = f"blkdebug:{inject}:{disk}" if inject else str(disk)
    cmd = [args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", "qemu64",
           "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none",
           "-nic", "none", "-serial", f"file:{serial}",
           "-chardev", "stdio,id=qmp,signal=off", "-mon", "chardev=qmp,mode=control",
           "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
           "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
           "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{esp}",
           "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1",
           "-drive", f"if=none,id=state,format=raw,cache=writeback,rerror=report,werror=report,file={drive}",
           "-device", "virtio-blk-pci,drive=state,disable-legacy=on,bootindex=2,bus=pcie.0,addr=0x06"]
    if present:
        cmd += ["-device", "i6300esb,bus=pcie.0,addr=0x07", "-action", "watchdog=reset"]
    events = []
    payload = b""
    incoming = b""
    finish = None
    timed_out = True
    captured = {}
    with stderr_path.open("wb") as err:
        p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err)
        try:
            limit = time.monotonic() + args.timeout
            p.stdin.write(b'{"execute":"qmp_capabilities","id":"observe"}\n')
            p.stdin.flush()
            while p.poll() is None and time.monotonic() < limit:
                if select.select([p.stdout], [], [], 0.05)[0]:
                    data = os.read(p.stdout.fileno(), 65536)
                    if not data:
                        break
                    incoming += data
                while b"\n" in incoming:
                    line, incoming = incoming.split(b"\n", 1)
                    msg = json.loads(line)
                    if "event" in msg:
                        events.append(msg)
                    elif "id" in msg:
                        captured[msg["id"]] = msg
                payload = serial.read_bytes() if serial.exists() else b""
                # Judge only complete lines: QEMU may be mid-way through writing
                # one, and a partial expected marker must not read as a failure.
                complete = payload[:payload.rfind(b"\n") + 1]
                # Health failure is itself expected in the write-fault case.
                filtered = complete.replace(b"EIDOLON_TRIAL_KERNEL_FAIL reason=health-commit", b"") if kind == "fault" else complete
                if BAD.search(filtered):
                    break
                if DONE in payload:
                    if finish is None:
                        finish = time.monotonic()
                    # The VM remains running; do not stop or reset it through QMP.
                    if time.monotonic() - finish >= (4.5 if kind == "healthy" else 0.25):
                        timed_out = False
                        break
        finally:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
            p.stdin.close()
            p.stdout.close()
            if serial.exists():
                payload = serial.read_bytes()
            output = args.build_dir / "serial"
            output.mkdir(parents=True, exist_ok=True)
            (output / f"watchdog-{name}.log").write_bytes(payload)
            (output / f"watchdog-{name}.qmp.json").write_text(json.dumps(events, indent=2) + "\n")
    require(not timed_out and "return" in captured.get("observe", {}) and DONE in payload,
            f"{name}: unexpected watchdog boot result\n{stderr_path.read_text(errors='replace')}\n"
            f"{payload[-6200:]!r}\nQMP: {events!r}")
    return payload, events


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", required=True, type=Path)
    p.add_argument("--timeout", default=25, type=float)
    args = p.parse_args()
    code, variables = firmware()
    base, (old, new), _ = raw_disk(args.build_dir)
    selector = args.build_dir / "trial-selector" / "BOOTX64.EFI"

    with tempfile.TemporaryDirectory(prefix="eidwd-") as folder:
        root = Path(folder)
        for kind in ("hang", "healthy", "absent", "fault"):
            session = root / kind
            session.mkdir()
            disk = session / "disk.raw"
            seed = bytearray(replace(base, journal(2, 1, 1, old, new)))
            seed[sector_range(1).start + 16] = 2 if kind == "hang" else 1
            disk.write_bytes(seed)
            inject = None
            if kind == "fault":
                inject = session / "health-write.err"
                inject.write_text('[inject-error]\nevent = "write_aio"\nsector = "34"\n'
                                  'errno = "5"\nonce = "on"\n')
            payload, observed = monitor(args, code, variables, kind, selector, disk, session, kind,
                                      present=kind != "absent", inject=inject)
            events = [e for e in observed if e["event"] in ("WATCHDOG", "RESET")]
            records = RUN.findall(payload)
            fallback = replace(seed, journal(3, 1, 2, old, new), journal(4, 1, 0, old))
            arm = b"EIDOLON_WATCHDOG_ARMED"
            disarm = b"EIDOLON_WATCHDOG_DISARMED"
            handoffs = re.findall(OK, payload, re.M)
            if kind in ("hang", "fault"):
                require([e["event"] for e in events] == ["WATCHDOG", "RESET"]
                        and events[0]["data"]["action"] == "reset"
                        and events[1]["data"]["guest"] is True, f"{kind}: {events!r}")
                if kind == "fault":
                    require(any(e["event"] == "BLOCK_IO_ERROR" and e["data"]["operation"] == "write"
                                for e in observed[:observed.index(events[0])]), "no QMP health write error")
                expected_records = 1 if kind == "hang" else 2
                require(len(records) == expected_records, kind)
                require(payload.count(arm) == 1 and disarm not in payload and len(handoffs) == 2
                        and payload.count(b"EIDOLON_TRIAL_SELECTOR_BEGIN") == 2, kind)
                marker = b"EIDOLON_WATCHDOG_HANG build=02" if kind == "hang" else b"EIDOLON_TRIAL_KERNEL_FAIL reason=health-commit"
                require(payload.count(marker) == 1 and payload.index(arm) < payload.index(marker)
                        < payload.index(b"EIDOLON_TRIAL_CONFIRMED"), kind)
                require(disk.read_bytes() == fallback and DURABLE not in payload, kind)
            elif kind == "healthy":
                require(not events and len(handoffs) == 1 and payload.count(disarm) == 1
                        and payload.index(arm) < payload.index(DURABLE) < payload.index(disarm), kind)
                require(len(records) == 1 and records[0][0] == b"02"
                        and records[0][1] == new[:32].hex().encode()
                        and int(records[0][2], 16) == 9
                        and records[0][3] == new[40:].hex().encode()
                        and int(records[0][4], 16) == 1, kind)
                healthy_disk = replace(seed, journal(3, 1, 2, old, new), health(1, new))
                require(disk.read_bytes() == healthy_disk, kind)
                run(args, code, variables, session, disk, "watchdog-healthy-reopen", 1, new, 0, "PROMOTED")
                require(disk.read_bytes() == replace(healthy_disk, journal(4, 1, 0, new)), kind)
            else:
                require(not events and len(handoffs) == 1 and arm not in payload and disarm not in payload
                        and b"EIDOLON_WATCHDOG_UNAVAILABLE" in payload
                        and b"EIDOLON_TRIAL_LAUNCH" not in payload, kind)
                require(disk.read_bytes() == replace(seed, journal(3, 1, 2, old, new)), kind)
            if kind != "healthy":
                expected_old = (b"01", old[:32].hex().encode(), b"0000000000000007",
                                old[40:].hex().encode(), b"0000000000000000")
                require(records and records[-1] == expected_old, kind)
            print(f"watchdog-{kind}: PASS", flush=True)


if __name__ == "__main__":
    main()
