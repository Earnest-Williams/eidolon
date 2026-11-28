#!/usr/bin/env python3
"""Boot an untrained Eidolon seed, then observe autonomous build and reboot."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

from check_boot import firmware
from check_trial import IMAGE, SPAN, STATE, config, journal, health, require
from check_txn import replace, sector_range
from check_block import SECTOR

PREFIX = bytes.fromhex("a53ad9c1e819432d9c0b46cf235788f6")
TAG = b"EIDOLON_M22_GENERATIONS"
RUN = re.compile(rb"^EIDOLON_GENERATION_RUNNING gen=(\d) cpu=(\w+) portable=(\d) "
                 rb"trial=(\d) image=([0-9a-f]{64})\r?$", re.M)
FINAL = re.compile(rb"EIDOLON_GENERATION_STABLE|EIDOLON_GENERATION_STOP reason=recovery-no-restage")
BAD = re.compile(rb"EIDOLON_(?:TRIAL_SELECTOR_FAIL|BOOT_FAIL|BLOCK_FAIL|HANDOFF_FAIL|NVME_FAIL)")


def sha(data):
    return hashlib.sha256(data).digest()


def state(gen, cpu, portable, parent=None):
    return (struct.pack("<QBB6x", gen, cpu, portable) + (parent or b"")).ljust(SECTOR, b"\0")


def identity(pe, gen, st):
    return sha(pe) + struct.pack("<Q", gen) + sha(st)


def write_slot(raw, slot, pe, st):
    base = (IMAGE+slot*SPAN)*SECTOR
    raw[base:base+len(pe)] = pe
    raw[sector_range(STATE+slot)] = st


def launch(args, code, vars_template, directory, disk, cpu, name, *,
           selector="generation-selector", terminal=FINAL, prefix="generations",
           power_cut=False, transport="virtio", nsid=1, logical=512, decoy_image=None, filesystem=None, fs_logical=4096):
    directory.mkdir()
    boot = directory / "esp/EFI/BOOT"
    boot.mkdir(parents=True)
    shutil.copyfile(args.build_dir / selector / "BOOTX64.EFI", boot / "BOOTX64.EFI")
    variables = directory / "vars.fd"
    shutil.copyfile(vars_template, variables)
    serial = directory / "serial"
    command = [args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", cpu,
               "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none",
               "-nic", "none", "-serial", f"file:{serial}",
               "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
               "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
               "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{directory / 'esp'}",
               "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1",
               "-drive", f"if=none,id=state,format=raw,cache=writeback,rerror=report,werror=report,file={disk}",
               "-device", "virtio-blk-pci,drive=state,disable-legacy=on,bootindex=2,bus=pcie.0,addr=0x06",
               "-device", "i6300esb,bus=pcie.0,addr=0x07", "-action", "watchdog=reset"]
    if transport == "nvme":
        at=command.index("virtio-blk-pci,drive=state,disable-legacy=on,bootindex=2,bus=pcie.0,addr=0x06")
        if filesystem is not None:
            command[at:at+1]=["nvme,id=nv,serial=EIDOLON-M36,bus=pcie.0,addr=0x06",
                "-device","nvme-ns,drive=state,bus=nv,nsid=1,bootindex=2",
                "-drive",f"if=none,id=storage,format=raw,cache=writeback,rerror=report,werror=report,file={filesystem}",
                "-device",f"nvme-ns,drive=storage,bus=nv,nsid=7,bootindex=3,logical_block_size={fs_logical},physical_block_size={fs_logical}"]
        elif nsid==1 and logical==512:
            command[at]="nvme,drive=state,serial=EIDOLON-M33,bootindex=2,bus=pcie.0,addr=0x06"
        else:
            decoy=directory/"decoy.raw"
            decoy_payload=bytes([0xa5])*(2048*512) if decoy_image is None else decoy_image
            decoy.write_bytes(decoy_payload)
            command[at:at+1]=["nvme,id=nv,serial=EIDOLON-M33,bus=pcie.0,addr=0x06",
                "-drive",f"if=none,id=decoy,format=raw,file={decoy}",
                "-device","nvme-ns,drive=decoy,bus=nv,nsid=1",
                "-device",f"nvme-ns,drive=state,bus=nv,nsid={nsid},bootindex=2,logical_block_size={logical},physical_block_size={logical}"]
    # No control channel and no host writes/reset after launch. Use an independent
    # serial observer, then terminate only after the guest announces a terminal state.
    import time
    error = directory / "stderr"
    with error.open("wb") as err, subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                                   stdout=subprocess.DEVNULL, stderr=err) as vm:
        try:
            until = time.monotonic() + args.timeout
            while time.monotonic() < until and vm.poll() is None:
                payload = serial.read_bytes() if serial.exists() else b""
                if terminal.search(payload) or BAD.search(payload):
                    break
                time.sleep(0.05)
        finally:
            if vm.poll() is None:
                vm.kill() if power_cut else vm.terminate()
            try:
                vm.wait(timeout=5)
            except subprocess.TimeoutExpired:
                vm.kill()
                vm.wait()
    payload = serial.read_bytes() if serial.exists() else b""
    output = args.build_dir / "serial"
    output.mkdir(parents=True, exist_ok=True)
    (output / f"{prefix}-{name}.log").write_bytes(payload)
    require(not BAD.search(payload) and terminal.search(payload),
            f"{name}: no terminal outcome\n{error.read_text(errors='replace')}\n{payload[-6200:]!r}")
    if transport=="nvme" and filesystem is None and (nsid!=1 or logical!=512):
        require(decoy.read_bytes()==decoy_payload,"NVMe decoy was modified")
    return payload


def check(args, code, variables, directory, name, cpu, feature, fault=0, reopen=True):
    seed = (args.build_dir / "generation-seed/BOOTX64.EFI").read_bytes()
    require(len(seed) <= SPAN*SECTOR and seed.count(PREFIX) == 1, "ambiguous seed recipe")
    off = seed.index(PREFIX) + len(PREFIX)
    require(seed[off:off+3] == b"\1\0\0", "not a first-generation seed")
    pes = [seed] + [seed[:off] + bytes((g, feature, int(g == 3))) + seed[off+3:] for g in (2, 3)]
    states = [state(1, 0, 0)]
    ids = [identity(seed, 1, states[0])]
    for g in (2, 3):
        states.append(state(g, feature, int(g == 3), ids[-1][:32] + ids[-1][40:]))
        ids.append(identity(pes[g-1], g, states[-1]))
    require(len({p[:32] for p in ids}) == 3, "identical generations")
    raw = bytearray(2048*SECTOR)
    raw[:len(TAG)] = TAG
    lba, conf = config(0, (len(seed), len(seed)))
    conf = bytearray(conf)
    conf[16:18] = bytes((1, fault))
    write_slot(raw, 0, seed, states[0])
    raw = replace(raw, (lba, bytes(conf)), journal(1, 0, 0, ids[0]))
    disk = directory / (name + ".raw")
    disk.write_bytes(raw)

    profile = b"avx2" if feature == 2 else b"scalar"
    def record(g, trial):
        return (str(g).encode(), b"auto" if g == 1 else profile, b"1" if g == 3 else b"0",
                str(trial).encode(), ids[g-1][:32].hex().encode())

    def verify(payload, records, promotions, resets):
        require([m.groups() for m in RUN.finditer(payload)] == records,
                f"{name}: wrong generation order or identity: {[m.groups() for m in RUN.finditer(payload)]}")
        require(payload.count(b"EIDOLON_KERNEL_OK post-exit-boot-services") == len(records)
                and payload.count(b"EIDOLON_TRIAL_PROMOTED") == promotions
                and payload.count(b"EIDOLON_GENERATION_HANDOFF reboot") == resets
                and b"restored=1" in payload, f"{name}: wrong boot lifecycle")
        require((b"EIDOLON_CPU_DISPATCH path=avx2" in payload) == (feature == 2),
                f"{name}: wrong CPU path")

    payload = launch(args, code, variables, directory / name, disk, cpu, name)
    expected = bytearray(raw)
    write_slot(expected, 1, pes[1], states[1])
    write_slot(expected, 0, pes[2], states[2])
    basic = [record(1, 0), record(2, 1), record(2, 0), record(3, 1)]
    if fault:
        verify(payload, basic + [record(2, 0)], 1, 3)
        require(b"injected-pre-health" in payload and
                b"reason=recovery-no-restage" in payload and
                b"EIDOLON_GENERATION_HEALTH gen=3" not in payload, "failed trial was not contained")
        expected = replace(expected, journal(6, 2, 2, ids[1], ids[2]),
                           journal(7, 2, 0, ids[1]), health(1, ids[1]))
    else:
        verify(payload, basic + [record(3, 0)], 2, 4)
        require(payload.count(b"02ca") >= 3, f"{name}: missing repeated native console proof")
        expected = replace(expected, journal(6, 2, 2, ids[1], ids[2]),
                           journal(7, 2, 0, ids[2]), health(2, ids[2]))
    got = disk.read_bytes()
    require(got == expected, f"{name}: wrong durable bytes at LBA "
            f"{next((i//SECTOR for i,(a,b) in enumerate(zip(got,expected)) if a!=b), -1)}")
    if reopen:
        reopened = launch(args, code, variables, directory / (name+"-reopen"), disk, cpu, name+"-reopen")
        verify(reopened, [record(2 if fault else 3, 0)], 0, 0)
        require(disk.read_bytes() == expected, f"{name}: cold boot rewrote stable disk")
    print(f"{name}: {profile.decode()}, " +
          ("watchdog returned to generation 2, no restage" if fault else "two autonomous handoffs; generation 3 stable"),
          flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--timeout", type=float, default=36)
    args = p.parse_args()
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eidolon-m22-") as tmp:
        directory = Path(tmp)
        check(args, code, variables, directory, "avx2", "Haswell", 2)
        check(args, code, variables, directory, "masked", "Haswell,-avx2", 1)
        check(args, code, variables, directory, "rollback", "Haswell", 2, fault=3)


if __name__ == "__main__":
    main()
