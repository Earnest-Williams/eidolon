#!/usr/bin/env python3
"""Drive isolated Q35 boots and independently check recipe choices and I/O."""
import argparse
import hashlib
import json
import os
import re
import shutil
import select
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from check_boot import firmware
from check_generations import identity, sha, state, write_slot
from check_trial import IMAGE, SPAN, STATE, config, journal, require
from check_txn import replace, sector_range
from check_block import SECTOR

TAG = b"EIDOLON_M23_RECIPE_BOOT"
OBS, LEDGER = 48, 352
FINAL = b"EIDOLON_RECIPE_IDLE"
RUN = re.compile(rb"EIDOLON_GENERATION_RUNNING gen=(\w+) cpu=(\w+) portable=(\d) trial=(\d)")
CHOICE = re.compile(rb"EIDOLON_RECIPE_CHOOSE ([\w-]+) key=([0-9a-f]{64})")


def key(name, fact, status, group, target, cpu=0):
    wire = bytes((1, 1, fact, status, group, target, cpu, 0)) + name
    return hashlib.sha256(wire.ljust(40, b"\0")).hexdigest().encode()


XOR_SCALAR = key(b"xor-dispatch", 0, 1, 1, 1)
XOR_AVX2 = key(b"xor-dispatch", 0, 3, 1, 2)
CAP_SCALAR = key(b"portable-console", 1, 3, 2, 1, 1)
CAP_AVX2 = key(b"portable-console", 1, 3, 2, 1, 2)


def inspect_seal(raw):
    require(sha(raw[:480]) == raw[480:], "invalid record checksum")
    return raw[:480]


def ledger(raw, expected):
    for i, (verdict, k) in enumerate(expected):
        w = inspect_seal(raw[sector_range(LEDGER+i)])
        want = b"EID23TRY" + struct.pack("<QB7x", i+1, verdict) + bytes.fromhex(k.decode())
        require(w == want.ljust(480, b"\0"), f"wrong ledger record {i+1}")
    require(raw[sector_range(LEDGER+len(expected))] == bytes(SECTOR), "phantom extra attempt")


def qmp_stats(vm):
    # QMP via inherited pipes, which also works on hosts that forbid sockets.
    def receive():
        require(select.select([vm.stdout], [], [], 4)[0], "QMP reply timed out")
        line = vm.stdout.readline()
        require(bool(line), "unexpected QMP EOF")
        return json.loads(line)
    require("QMP" in receive(), "no QMP greeting")
    def read(command):
        vm.stdin.write(json.dumps({"execute": command, "id": command}).encode() + b"\n")
        vm.stdin.flush()
        for _ in range(100):
            result = receive()
            if result.get("id") == command:
                require("return" in result, f"QMP error: {result}")
                return result["return"]
        raise RuntimeError("too many unrelated QMP events")
    read("qmp_capabilities")
    nodes = read("query-blockstats")
    state = [node["stats"] for node in nodes if node.get("device") == "state"]
    require(len(state) == 1, f"could not find state drive stats: {nodes}")
    return {k: state[0][k] for k in ("wr_operations", "wr_bytes", "flush_operations")}


def boot(args, code, variables, disk, root, name, cpu, recovery=False, selector_name="recipe-selector", log_prefix="recipes"):
    wd = root / name
    esp = wd / "esp/EFI/BOOT"
    esp.mkdir(parents=True)
    selector = args.build_dir / selector_name / "BOOTX64.EFI"
    shutil.copyfile(selector, esp / "BOOTX64.EFI")
    shutil.copyfile(variables, wd / "vars.fd")
    ser, err = wd/"serial", wd/"stderr"
    argv = [args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", cpu,
            "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none",
            "-nic", "none", "-serial", f"file:{ser}", "-chardev", "stdio,id=qmp,signal=off", "-mon", "chardev=qmp,mode=control",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={wd/'vars.fd'}",
            "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{wd/'esp'}",
            "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1",
            "-drive", f"if=none,id=state,format=raw,cache=writeback,rerror=report,werror=report,file={disk}",
            "-device", "virtio-blk-pci,drive=state,disable-legacy=on,bootindex=2,bus=pcie.0,addr=0x06",
            "-device", "i6300esb,bus=pcie.0,addr=0x07", "-action", "watchdog=reset"]
    terminal = b"EIDOLON_PCI_DONE" if recovery else FINAL
    valid = False
    stats = {}
    with err.open("wb") as errfile, subprocess.Popen(argv, stdin=subprocess.PIPE,
                                                        stdout=subprocess.PIPE, stderr=errfile, bufsize=0) as vm:
        try:
            until = time.monotonic() + args.timeout
            while time.monotonic() < until and vm.poll() is None:
                log = ser.read_bytes() if ser.exists() else b""
                if terminal in log:
                    # Observe only; all stage/health reboots come from the guest.
                    stats = qmp_stats(vm)
                    valid = True
                    break
                if b"EIDOLON_BOOT_FAIL" in log or b"EIDOLON_BLOCK_FAIL" in log or (
                        not recovery and b"EIDOLON_TRIAL_SELECTOR_FAIL" in log):
                    break
                time.sleep(0.04)
        finally:
            if vm.poll() is None:
                vm.terminate()
            try:
                vm.wait(timeout=4)
            except subprocess.TimeoutExpired:
                vm.kill()
                vm.wait()
    payload = ser.read_bytes() if ser.exists() else b""
    out = args.build_dir / "serial"
    out.mkdir(parents=True, exist_ok=True)
    (out/f"{log_prefix}-{name}.log").write_bytes(payload)
    (out/f"{log_prefix}-{name}.stats.json").write_text(json.dumps(stats, sort_keys=True) + "\n")
    require(valid, f"{name} didn't reach its terminal point\n{err.read_text()}\n{payload[-4700:]!r}")
    return payload, stats


def idle(before, disk, log, stats, msg):
    require(disk.read_bytes() == before and not any(stats.values()) and
            b"EIDOLON_GENERATION_HANDOFF" not in log and not CHOICE.findall(log),
            f"{msg}: expected untouched disk and zero resets; got {stats}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=32)
    args = p.parse_args()
    code, variables = firmware()
    seed = (args.build_dir / "recipe-seed/BOOTX64.EFI").read_bytes()
    require(len(seed) <= SPAN*SECTOR, "image too large")
    raw = bytearray(2048*SECTOR)
    raw[:len(TAG)] = TAG
    st = state(1, 0, 0)
    lba, conf = config(0, (len(seed), len(seed)))
    conf = bytearray(conf)
    conf[16:18] = b"\x01\x01"  # Watchdog and deliberate failure of scalar capsule trial.
    write_slot(raw, 0, seed, st)
    raw = replace(raw, (lba, bytes(conf)), journal(1, 0, 0, identity(seed, 1, st)))
    with tempfile.TemporaryDirectory(prefix="e23-") as temp:
        root = Path(temp)
        disk = root / "disk.raw"
        disk.write_bytes(raw)
        run = lambda name, cpu, **kw: boot(args, code, variables, disk, root, name, cpu, **kw)
        def log_is(log, generation, path, capsule):
            require(f"EIDOLON_RECIPE_IDLE gen={generation:02x} cpu={path} portable={capsule}".encode() in log,
                    f"wrong idle profile for {generation}")
        a, stats = run("initial-scalar-reject", "Haswell,-avx2")
        require(stats["wr_operations"] > 0 and
                CHOICE.findall(a) == [(b"xor-dispatch", XOR_SCALAR), (b"portable-console", CAP_SCALAR)] and
                b"injected-pre-health" in a and a.count(b"EIDOLON_TRIAL_PROMOTED") == 1
                and a.count(b"EIDOLON_GENERATION_HANDOFF reboot") == 3
                and b"EIDOLON_RECIPE_FACTS avx2=1 capsule=0 irrelevant-aes=1" in a,
                "failed trial did not run and recover autonomously")
        log_is(a, 2, "scalar", 0)
        failed = disk.read_bytes()
        ledger(failed, [(1, XOR_SCALAR), (2, CAP_SCALAR)])
        require(inspect_seal(failed[sector_range(OBS)])[:17] == b"EID23OBS\x01\x03\0\0\0\0\0\0\1",
                "wrong persisted scalar observations")
        print("scalar capsule trial rejected; watchdog restored generation 2; rejection persisted", flush=True)

        a, stats = run("unchanged", "Haswell,-avx2")
        log_is(a, 2, "scalar", 0)
        idle(failed, disk, a, stats, "unchanged")
        require(b"EIDOLON_RECIPE_SKIP rejected portable-console key="+CAP_SCALAR in a, "rejected recipe not skipped")
        a, stats = run("irrelevant-aes-masked", "Haswell,-avx2,-aes")
        log_is(a, 2, "scalar", 0)
        idle(failed, disk, a, stats, "unrelated CPUID change")
        require(b"irrelevant-aes=0" in a and b"key="+CAP_SCALAR in a, "irrelevant change not exercised")
        print("unchanged and unrelated AES-change boots: zero block writes, flushes or extra reboots", flush=True)

        a, stats = run("relevant-avx2-exposed", "Haswell,-aes")
        log_is(a, 4, "avx2", 1)
        require(stats["wr_operations"] > 0 and CHOICE.findall(a) == [(b"xor-dispatch", XOR_AVX2),
                (b"portable-console", CAP_AVX2)] and a.count(b"EIDOLON_TRIAL_PROMOTED") == 2 and
                a.count(b"EIDOLON_GENERATION_HANDOFF reboot") == 4 and
                b"EIDOLON_RECIPE_CAPSULE binding=avx2\r\n02ca" in a.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"),
                "relevant change did not produce a new successful capsule attempt")
        latest = disk.read_bytes()
        ledger(latest, [(1, XOR_SCALAR), (2, CAP_SCALAR), (1, XOR_AVX2), (1, CAP_AVX2)])
        require(inspect_seal(latest[sector_range(OBS)])[:17] == b"EID23OBS\x03\x03\0\0\0\0\0\0\2",
                "wrong persisted AVX2 observations")
        a, stats = run("avx2-steady", "Haswell,-aes")
        idle(latest, disk, a, stats, "steady AVX2")
        log_is(a, 4, "avx2", 1)
        print("live AVX2 restored: same capsule recipe accepted against a new proven binding; next boot idle", flush=True)

        damaged = bytearray(latest)
        damaged[(IMAGE+SPAN)*SECTOR] ^= 1  # Damage confirmed gen 4 image on inactive-from-firmware media.
        disk.write_bytes(damaged)
        a, stats = run("recovery-floor", "Haswell,-aes", recovery=True)
        require(b"EIDOLON_TRIAL_SELECTOR_FAIL reason=confirmed-pair" in a and
                b"EIDOLON_RECOVERY_FLOOR read-only" in a and b"EIDOLON_KERNEL_OK post-exit-boot-services" in a and
                not RUN.search(a), "independent rescue seed failed")
        idle(damaged, disk, a, stats, "recovery")
        print("damaged confirmed image: immutable recovery seed boots read-only", flush=True)


if __name__ == "__main__":
    main()
