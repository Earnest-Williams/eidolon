"""Verify run-time driver builds against QEMU's DTB and known backing bytes."""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

from check import parse_fdt

DONE = b"EIDOLON_ARMVIRT done\n"
BASE = 0x0A000000
VERSION = 1 << 32
BLOCK_FEATURES = 2 | 4 | 32 | 64


def hash64(raw):
    h = 0xCBF29CE484222325
    for byte in raw:
        h = ((h ^ byte) * 0x100000001B3) & ((1 << 64) - 1)
    return h


def wait_boot(cmd, directory):
    serial = directory / "serial.log"
    serial.write_bytes(b"")
    cmd = cmd + ["-serial", "file:" + str(serial)]
    (directory / "command.json").write_text(json.dumps(cmd, indent=2) + "\n")
    with (directory / "stderr.log").open("wb") as err, subprocess.Popen(cmd, stderr=err) as proc:
        try:
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline and proc.poll() is None:
                result = serial.read_bytes()
                if result.endswith(DONE):
                    return result.decode()
                time.sleep(0.01)
            raise RuntimeError((directory.name, proc.poll(), serial.read_bytes()[-2500:],
                                (directory / "stderr.log").read_text()))
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def uint(b):
    return int.from_bytes(b, "big")


def run(args, name, blocks=(), rng=None, net=None, opt="eidolon.drivers=on",
        legacy=False, no_dma=False, gic=3):
    # Blocks are (slot, logical sector bytes, readonly, queue size, inject EIO).
    directory = args.out / name
    directory.mkdir(parents=True, exist_ok=True)
    machine = f"virt-10.0,gic-version={gic}"
    cmd = [args.qemu, "-machine", machine, "-cpu", "cortex-a57", "-accel", "tcg", "-m", "128",
           "-nodefaults", "-display", "none", "-monitor", "none", "-kernel", str(args.image),
           "-global", f"virtio-mmio.force-legacy={'on' if legacy else 'off'}"]
    if opt:
        cmd += ["-append", opt]
    expect = {}
    for slot, logical, ro, queue, err in blocks:
        addr = BASE + slot * 0x200
        raw = hashlib.shake_256(bytes((slot,))).digest(64 * 1024)
        path = directory / f"disk-{slot}.img"
        path.write_bytes(raw)
        image = str(path)
        if err:
            fault = directory / "blkdebug.conf"
            fault.write_text('[inject-error]\nevent = "read_aio"\nerrno = "5"\n')
            image = f"blkdebug:{fault}:{path}"
        cmd += ["-drive", f"if=none,id=d{slot},file={image},format=raw,rerror=report,readonly={'on' if ro else 'off'}",
                "-device", f"virtio-blk-device,drive=d{slot},bus=virtio-mmio-bus.{slot},"
                f"logical_block_size={logical},physical_block_size={logical},queue-size={queue}"]
        expect[addr] = (2, logical, ro, err, raw, path)
    if rng is not None:
        cmd += ["-object", "rng-random,id=r,filename=/dev/zero",
                "-device", f"virtio-rng-device,rng=r,bus=virtio-mmio-bus.{rng}"]
        expect[BASE + rng * 0x200] = (4,)
    if net is None:
        cmd += ["-nic", "none"]
    else:
        cmd += ["-netdev", "hubport,id=n,hubid=0",
                "-device", f"virtio-net-device,netdev=n,bus=virtio-mmio-bus.{net}"]
    dtb = directory / "board.dtb"
    dump = list(cmd)
    dump[2] += f",dumpdtb={dtb}"
    subprocess.run(dump, check=True, capture_output=True, timeout=8)
    if no_dma:
        raw = bytearray(dtb.read_bytes())
        end = uint(raw[12:16]) + uint(raw[32:36])
        raw[4:8] = end.to_bytes(4, "big")
        dtb.write_bytes(raw[:end].replace(b"dma-coherent\0", b"dma-inherent\0"))
        cmd += ["-dtb", str(dtb)]
    nodes, _ = parse_fdt(dtb)
    text = wait_boot(cmd, directory)
    records = defaultdict(dict)
    inventories = {}
    for line in text.splitlines():
        tag, *values = line.split()
        if tag.startswith("D-"):
            addr, *nums = map(lambda s: int(s, 16), values)
            records[addr].setdefault(tag, []).append(nums)
        if tag == "V":
            addr, magic, ver, typ, vendor = map(lambda s: int(s, 16), values)
            if typ:
                assert magic == 0x74726976 and ver == (1 if legacy else 2) and vendor
                inventories[addr] = typ
    if net is not None:
        assert inventories.pop(BASE + net * 0x200) == 1
    assert inventories == {a: meta[0] for a, meta in expect.items()}
    enabled = "eidolon.drivers=on" in opt.split() and not no_dma
    assert records.keys() == (expect.keys() if enabled else set()), (name, records)
    for a, meta in expect.items():
        kind = meta[0]
        if kind == 2:
            _, logical, ro, err, raw, p = meta
            assert p.read_bytes() == raw, (name, "disk changed")
        if not enabled:
            continue
        rec = records[a]
        props = nodes[f"/virtio_mmio@{a:x}"]
        root = nodes["/"]
        ints = props["interrupts"][1]
        want_resource = [kind, uint(props["reg"][1][8:]), uint(root["interrupt-parent"][1])]
        want_resource += [uint(ints[i:i+4]) for i in (0, 4, 8)]
        assert rec["D-resource"] == [want_resource]
        if legacy:
            assert set(rec) == {"D-resource", "D-skip"} and rec["D-skip"] == [[2]]
            continue
        if kind == 2 and logical > 4096:
            assert set(rec) == {"D-resource", "D-fail"} and rec["D-fail"] == [[4]]
            continue
        (ident, offered, negotiated, qmax, queue, cap, size, size_max, seg_max, bytes_, count,
         *ops), = rec["D-plan"]
        assert ident == kind
        assert negotiated == (VERSION | (offered & BLOCK_FEATURES if kind == 2 else 0))
        assert queue == min(16, 1 << (qmax.bit_length() - 1))
        assert len(ops) == count * 2
        if kind == 2:
            expected_ops = ([1, 16, 2, logical//2, 2, logical//2, 3, 1]
                            if logical >= 1024 and seg_max >= 2 else [1, 16, 2, logical, 3, 1])
            assert size == bytes_ == logical and cap == len(raw)//512 and (not size_max or size_max >= logical)
            assert bool(offered & 32) == bool(negotiated & 32) == ro
            assert ops == expected_ops
            if err:
                assert set(rec) == {"D-resource", "D-plan", "D-fail"} and rec["D-fail"] == [[5]], (name, rec)
                continue
            assert rec["D-io"] == [[0, logical, hash64(raw[:logical])],
                                   [(len(raw)-logical)//512, logical, hash64(raw[-logical:])]]
        else:
            assert ops == [2, 32] and bytes_ == 32 and size == cap == 0
            assert rec["D-io"] == [[0, 32, 0]], "RNG completion length or entropy logging"
        assert rec["D-pass"] == [[]] and set(rec) == {"D-resource", "D-plan", "D-io", "D-pass"}
    print(f"{name}: PASS")
    for _, _, _, _, _, p in (m for m in expect.values() if m[0] == 2):
        p.unlink()
    return {f"{a:08x}": rec for a, rec in records.items()}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--qemu", default=os.environ.get("QEMU_ARMVIRT", "qemu-system-aarch64"))
    args = ap.parse_args()
    args.image = args.image.resolve()
    args.out = args.out.resolve()
    profiles = {
        "mixed": dict(blocks=[(1,512,True,4,False),(22,4096,False,32,False)], rng=12, net=31),
        "gic2-remap": dict(blocks=[(31,2048,True,8,False)], rng=0, gic=2),
        "legacy-no-attach": dict(blocks=[(24,512,True,4,False)], rng=0, legacy=True),
        "policy-off": dict(blocks=[(3,512,True,4,False)], rng=30, opt="not-eidolon.drivers=on"),
        "noncoherent-no-attach": dict(blocks=[(5,512,True,4,False)], rng=1, no_dma=True),
        "geometry-refused": dict(blocks=[(5,8192,True,8,False)], rng=21),
        "io-error-fallback": dict(blocks=[(1,512,True,4,True),(2,4096,True,16,False)], rng=6),
        "empty": dict(),
    }
    summary = {name:run(args, name, **kwargs) for name, kwargs in profiles.items()}
    result = {"image_sha256":hashlib.sha256(args.image.read_bytes()).hexdigest(), "profiles":summary}
    (args.out / "summary.json").write_text(json.dumps(result, indent=2) + "\n")
    print(f"{len(profiles)} driver profiles verified with image {result['image_sha256']}")


if __name__ == "__main__":
    main()
