#!/usr/bin/env python3
"""Independent EFS image model; Q35 cold mounts across native NVMe geometries."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import tempfile
from inspect_efs import evaluate, export

from check_boot import firmware
from check_generations import launch
from check_trial import require
from mkefs import BANK, BLOCK, EXT_PER, FIRST, block, build_image, crc

BLOCKS = 128
BASE = {"/work/weights.bin": bytes((i * 17 + (i >> 8) + 9) & 255 for i in range(3 * BLOCK)),
        "/work/delete.me": b"remove me", "/system/keep.bin": b"\x87"}
BASE.update({f"/system/file{i:02}": bytes([i]) for i in range(23)})
TERMINAL = re.compile(rb"EIDOLON_FS_(?:VERIFIED gen=[0-9a-f]{4}|CUT stage=pre-publication|FAIL [^\n]*)\r?\n")


def decode(raw, generation):
    bank = 0 if generation == 1 else BLOCKS - 1
    superblock = raw[bank * BLOCK:(bank + 1) * BLOCK]
    magic, version, bs, blocks, gen, root = struct.unpack_from("<8sIIQQQ", superblock)
    require((magic, version, bs, blocks, gen, root) ==
            (b"EIDFS002", 2, BLOCK, BLOCKS, generation, 1 if generation == 1 else 1+BANK), "super header")

    def checked(i, magic):
        data = raw[i * BLOCK:(i + 1) * BLOCK]
        require(data[:8] == magic and struct.unpack_from("<I", data, BLOCK - 4)[0] == crc(data[:-4]),
                f"CRC / magic, block {i}")
        return data

    checked(bank, b"EIDFS002")
    index = checked(root, b"EFSROOT2")
    leaves, count, nr = struct.unpack_from("<III", index, 16)
    all_runs = []
    for i in range(0, nr, EXT_PER):
        ext = checked(root+5+i//EXT_PER, b"EFSEXT02")
        for j in range(min(nr-i, EXT_PER)):
            all_runs.append(struct.unpack_from("<IIQ", ext, 32+16*j))
    require(leaves >= 2, "test must span leaves")
    result = {}
    locations = {}
    for l in range(leaves):
        anchor, addr = struct.unpack_from("<72sQ", index, 32 + l * 80)
        leaf = checked(addr, b"EFSLEAF2")
        require(anchor == leaf[32:104], "index key")
        for j in range(struct.unpack_from("<I", leaf, 20)[0]):
            off = 32 + 192 * j
            name, size, kind, runs, first = struct.unpack_from("<72sQIII", leaf, off)
            name = name.rstrip(b"\0").decode()
            if kind != 1:
                continue
            data = bytearray((size + BLOCK - 1) // BLOCK * BLOCK)
            for i in range(runs):
                x, n, physical = all_runs[first+i]
                data[x * BLOCK:(x + n) * BLOCK] = raw[physical * BLOCK:(physical + n) * BLOCK]
                for k in range(n):
                    locations[name, x + k] = physical + k
            result[name] = bytes(data[:size])
    require(count > len(result), "directories not present")
    return result, locations


def other_volume():
    disk = bytearray(build_image(128, {"/other": b"decoy"}))
    disk[64] ^= 0xff
    struct.pack_into("<I", disk, BLOCK-4, crc(disk[:BLOCK-4]))
    return bytes(disk)


def inspect_test(disk, root):
    with disk.open("rb") as f:
        r = evaluate(f)
        require(r["selected"] == 2 and r["previous_only_blocks"] == 3, "inspector generation/ownership")
        v = next(b for b in r["banks"] if b["generation"] == 2)
        o = root / "export.bin"
        require(v["files"]["/work/agents/task.bin"]["sparse_blocks"] == [[0, 3]], "inspector sparse map")
        export(f, v["files"]["/work/agents/task.bin"], o)
        require(o.read_bytes() == bytes(3*BLOCK+19)+b"LUAU\n\x00P", "inspector export")


def scenario(args, code, variables, root, case, logical):
    name = f"{case}-{logical}"
    raw = build_image(BLOCKS, BASE)
    disk = root / (name + ".raw")
    disk.write_bytes(raw)
    nsid = 7 if logical == 4096 else 1

    def run(op, suffix="", gen=1):
        label = name + "-" + op + suffix
        log = launch(args, code, variables, root / label, disk, "Haswell", label,
                     selector=f"efs-{op}", terminal=TERMINAL, prefix="efs",
                     transport="nvme", nsid=nsid, logical=logical, power_cut=op == "cut",
                     decoy_image=other_volume() if logical == 4096 else None)
        require(b"EIDOLON_KERNEL_OK post-exit-boot-services" in log, "firmware exit not observed")
        require(f"EIDOLON_FS_NVME ns={nsid:08x} sector={logical:04x}".encode() in log, "wrong media")
        witness = (b"EIDOLON_FS_CUT stage=pre-publication" if op == "cut" else
                   f"EIDOLON_FS_VERIFIED gen={gen:04x}".encode())
        require(witness in log, f"{label}: {log[-2200:]!r}")

    if case == "discard":
        run("discard")
        require(disk.read_bytes() == raw, "discard wrote to disk")
        run("reopen")
    elif case == "cut":
        run("cut")
        cut = disk.read_bytes()
        require(cut[:(1+BANK)*BLOCK] == raw[:(1+BANK)*BLOCK] and cut[-BLOCK:] == raw[-BLOCK:] and cut != raw,
                "cut did not leave unreferenced data with original superblocks")
        run("reopen")
        require(disk.read_bytes() == cut, "read-only mount altered disk")
        run("edit", "-retry", 2)
        run("reopen", "-retry", 2)
    else:
        run("edit", gen=2)
        current = disk.read_bytes()
        original, old_phys = decode(current, 1)
        newer, new_phys = decode(current, 2)
        expected = dict(BASE)
        k = "/work/weights.bin"
        expected[k] = BASE[k][:BLOCK-3] + b"EID\x004\xff\x13" + BASE[k][BLOCK+4:]
        expected["/work/agents/task.bin"] = bytes(3*BLOCK+19) + b"LUAU\n\x00P"
        del expected["/work/delete.me"]
        require(original == BASE and newer == expected, "old/new independent disk decode differs")
        dirty = {key for key, addr in new_phys.items() if addr != old_phys.get(key)}
        require(dirty == {(k, 0), (k, 1), ("/work/agents/task.bin", 3)}, "unchanged pages were recopied")
        require({i for i in range(FIRST, BLOCKS-1) if
                 raw[i*BLOCK:(i+1)*BLOCK] != current[i*BLOCK:(i+1)*BLOCK]} ==
                {new_phys[key] for key in dirty}, "unexpected data writes")
        run("reopen", gen=2)
        inspect_test(disk, root / (name + "-reopen"))
        require(disk.read_bytes() == current, "read-only mount altered disk")
        for label, at, gen in [("bad-mirror", (BLOCKS-1)*BLOCK + 40, 1),
                               ("bad-new-leaf", (3+BANK)*BLOCK + 61, 1),
                               ("bad-primary-marker", 0, 2)]:
            broken = bytearray(current)
            broken[at] ^= 1
            disk.write_bytes(broken)
            run("reopen", "-" + label, gen)
            with disk.open("rb") as f:
                inspect = evaluate(f)
                require(inspect["selected"] == gen and any("reason" in row for row in inspect["banks"]),
                        "inspector fallback reason")
            require(disk.read_bytes() == broken, "recovery scan altered disk")
    print(name + ": PASS", flush=True)


def worker(args, code, variables, root, cut):
    name = "worker-cut" if cut else "worker"
    disk = root / (name + ".raw")
    raw = build_image(256, {"/system/keep.bin": b"unchanged"}, ("/work",))
    disk.write_bytes(raw)
    for op, suffix, gen in [(name, "-stage", 1 if cut else 2),
                            ("worker-reopen", "-cold", 1 if cut else 2)]:
        stopping = op == "worker-cut"
        log = launch(args, code, variables, root / (name + suffix), disk, "Haswell", name + suffix,
                     selector=f"efs-{op}", terminal=TERMINAL, prefix="efs",
                     transport="nvme", nsid=7, logical=4096, power_cut=stopping)
        wanted = (b"EIDOLON_FS_CUT stage=pre-publication" if stopping else
                  f"EIDOLON_FS_VERIFIED gen={gen:04x}".encode())
        require(wanted in log and b"EIDOLON_KERNEL_OK post-exit-boot-services" in log,
                f"{name}{suffix}: {log[-2200:]!r}")
    final = disk.read_bytes()
    require(final != raw and final[:(1+BANK)*BLOCK] == raw[:(1+BANK)*BLOCK],
            "staging or prior metadata incorrect")
    require((final[-BLOCK:] == raw[-BLOCK:]) == cut, "unexpected superblock publication")
    print(name + ": streamed 320 KiB+ over scoped service, cold recovery PASS", flush=True)


def check_v1_inspector(root):
    disk = root / "v1-archive.raw"
    raw = bytearray(64*BLOCK)
    raw[:BLOCK] = block(struct.pack("<8sIIQQQ", b"EIDFS001", 1, BLOCK, 64, 1, 1))
    row = struct.pack("<72sQIIIIQ", b"/old", 3, 1, 1, 0, 1, 11).ljust(192, b"\0")
    raw[BLOCK:2*BLOCK] = block(struct.pack("<8sQIIQ", b"EFSROOT1", 1, 1, 1, 0)+row[:72]+
                              struct.pack("<Q", 2))
    raw[2*BLOCK:3*BLOCK] = block(struct.pack("<8sQIIQ", b"EFSLEAF1", 1, 0, 1, 0)+row)
    raw[11*BLOCK:11*BLOCK+3] = b"old"
    disk.write_bytes(raw)
    with disk.open("rb") as f:
        report = evaluate(f)
        require(report["selected"] == 1 and report["banks"][0]["format"] == 1, "v1 archive")
        out = root / "old.out"
        export(f, report["banks"][0]["files"]["/old"], out)
        require(out.read_bytes() == b"old", "v1 export")
    print("inspector: v1 archive validation and export PASS", flush=True)


def random_namespace_reopen(args, code, variables, root, logical):
    """Build a marker-2 image independently of the C writer, then cold boot."""
    name = f"random-id-{logical}"
    raw = bytearray(build_image(BLOCKS, BASE))
    ids = {"/": secrets.token_bytes(16)}
    locators = {"/": 1}

    def seal(index, data):
        struct.pack_into("<I", data, BLOCK-4, crc(data[:-4]))
        raw[index*BLOCK:(index+1)*BLOCK] = data

    superblock, index = raw[:BLOCK], raw[BLOCK:2*BLOCK]
    incompat = struct.unpack_from("<Q", superblock, 56)[0]
    struct.pack_into("<Q", superblock, 56, incompat | 12)
    seal(0, superblock)
    leaves, count = struct.unpack_from("<II", index, 16)
    struct.pack_into("<I", index, 28, 2)
    struct.pack_into("<Q", index, 352, count+2)
    index[360:376] = ids["/"]
    seal(1, index)

    for i in range(leaves):
        addr = 2+i
        leaf = raw[addr*BLOCK:(addr+1)*BLOCK]
        for j in range(struct.unpack_from("<I", leaf, 20)[0]):
            off = 32+192*j
            path = bytes(leaf[off:off+72]).rstrip(b"\0").decode("ascii")
            parent = path.rsplit("/", 1)[0] or "/"
            locators[path], ids[path] = len(locators)+1, secrets.token_bytes(16)
            struct.pack_into("<QQ16s", leaf, off+92, locators[path], locators[parent], ids[path])
        seal(addr, leaf)

    disk = root / (name + ".raw")
    disk.write_bytes(raw)
    with disk.open("rb") as f:
        parsed = evaluate(f)
    require(parsed["selected"] == 1 and parsed["banks"][0]["namespace_mode"] == 2,
            "inspector rejected an independently built random-ID image")
    expected = ids["/work/weights.bin"].hex()
    nsid = 7 if logical == 4096 else 1
    for trial in (0, 1):
        log = launch(args, code, variables, root / f"{name}-{trial}", disk, "Haswell", name,
                     selector="efs-reopen", terminal=TERMINAL, prefix="efs",
                     transport="nvme", nsid=nsid, logical=logical)
        require(f"EIDOLON_FS_NVME ns={nsid:08x} sector={logical:04x}".encode() in log, "wrong media")
        require(f"EIDOLON_FS_RANDOM_ID {expected}".encode() in log and
                b"EIDOLON_FS_VERIFIED gen=0001" in log, f"{name}: {log[-2200:]!r}")
    require(disk.read_bytes() == raw, "random-ID cold reopen changed the disk")
    print(f"random namespace {logical}: portable wire, stable native identity and cold file data PASS", flush=True)


def check_formatter(root):
    source = root / "weights.gguf"
    source.write_bytes(b"model-bytes")
    img = root / "aligned.raw"
    mkefs = Path(__file__).with_name("mkefs.py")
    cmd = [sys.executable, str(mkefs), str(img)]
    subprocess.run(cmd + ["--blocks", "263000", "--file", f"/models/a={source}",
                          "--align", "/models/a=2M", "--file", f"/models/b={source}",
                          "--align", "/models/b=1G"], check=True)
    with img.open("rb") as f:
        for offset in (2**21, 2**30):
            f.seek(offset)
            require(f.read(11) == b"model-bytes", "wrong aligned payload")
    require(subprocess.run(cmd, capture_output=True).returncode != 0, "formatter overwrote an existing image")
    print("formatter: 2 MiB and 1 GiB offsets and exclusive creation PASS", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    ap.add_argument("--machine", required=True)
    ap.add_argument("--build-dir", type=Path, required=True)
    ap.add_argument("--timeout", type=float, default=42)
    args = ap.parse_args()
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eidolon-m34-") as tmp, ThreadPoolExecutor(max_workers=3) as pool:
        check_formatter(Path(tmp))
        check_v1_inspector(Path(tmp))
        jobs = [pool.submit(scenario, args, code, variables, Path(tmp), case, logical)
                for case, logical in [("commit", 512), ("commit", 4096), ("cut", 512), ("discard", 4096)]]
        jobs += [pool.submit(worker, args, code, variables, Path(tmp), cut) for cut in (False, True)]
        jobs += [pool.submit(random_namespace_reopen, args, code, variables, Path(tmp), logical)
                 for logical in (512, 4096)]
        for job in jobs:
            job.result()


if __name__ == "__main__":
    main()
