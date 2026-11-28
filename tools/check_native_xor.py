#!/usr/bin/env python3
"""Verify guest-generated text bytes, post-handoff execution and semantic rollback."""
import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from check_boot import firmware
from check_generations import identity, sha, state, write_slot
from check_recipes import boot, idle, ledger, XOR_AVX2, XOR_SCALAR, CAP_AVX2, CAP_SCALAR
from check_trial import IMAGE, SPAN, STATE, config, journal, require
from check_txn import replace, sector_range
from check_block import SECTOR

TAG = b"EIDOLON_M24_NATIVE_XOR"
PREFIX = bytes.fromhex("e60b51c971af43fe9b12a476fd883c56")
POOL = 128
EMIT = re.compile(rb"EIDOLON_NATIVE_EMIT kind=(avx2|scalar) bytes=([0-9a-f]{2}) pool-sha256=([0-9a-f]{64})")
PROVEN = b"EIDOLON_NATIVE_PROOF accepted"
REJECT = b"EIDOLON_NATIVE_PROOF rejected"


def capture_pool(pe):
    require(pe.count(PREFIX) == 1, "not one uniquely identified pool")
    start = pe.index(PREFIX)+len(PREFIX)
    coff = struct.unpack_from("<I", pe, 0x3c)[0]
    require(pe[coff:coff+4] == b"PE\0\0", "not a PE image")
    count = struct.unpack_from("<H", pe, coff+6)[0]
    opts = struct.unpack_from("<H", pe, coff+20)[0]
    containing = []
    for i in range(count):
        base = coff+24+opts+40*i
        raw_size, raw_off = struct.unpack_from("<II", pe, base+16)
        if raw_off <= start and start+POOL <= raw_off+raw_size:
            containing.append(struct.unpack_from("<I", pe, base+36)[0])
    require(len(containing) == 1 and containing[0] & 0xe0000000 == 0x60000000,
            "pool must be in readable/executable, non-writable PE text")
    return pe[start:start+POOL], start


def disassemble(args, file, pool, kind, faulty):
    file.write_bytes(pool)
    output = subprocess.check_output([args.objdump, "-D", "-b", "binary", "-m", "i386:x86-64",
                                      "--stop-address=" + ("36" if kind==2 else "97"), str(file)], text=True)
    file.with_suffix(".disassembly.txt").write_text(output)
    count = lambda op: len(re.findall(r"\s" + op + r"\s", output))
    require(count("ret") == 1, output)
    if kind == 2:
        require(count("vmovdqu") == 4 and count("vpor" if faulty else "vpxor")==2 and
                count("vpxor" if faulty else "vpor")==0 and count("vzeroupper")==1, output)
    else:
        require(count("mov") == 16 and count("or" if faulty else "xor")==8 and
                count("xor" if faulty else "or")==0, output)


def initial(seed, fault):
    raw = bytearray(2048*SECTOR)
    raw[:len(TAG)] = TAG
    st = state(1, 0, 0)
    lba, conf = config(0, (len(seed),len(seed)))
    conf = bytearray(conf)
    conf[16:18] = bytes((1, fault))
    write_slot(raw, 0, seed, st)
    return replace(raw, (lba,bytes(conf)), journal(1,0,0,identity(seed,1,st)))


def verify(args, code, variables, root, seed, case, cpu, kind, faulty=0):
    n = len(seed)
    disk = root / f"{case}.raw"
    disk.write_bytes(initial(seed, 2 if faulty else 0))
    kwargs = dict(selector_name="native-selector", log_prefix="native")
    payload, stats = boot(args, code, variables, disk, root, case, cpu, **kwargs)
    branch = b"avx2" if kind == 2 else b"scalar"
    hits = EMIT.findall(payload)
    require(len(hits) == 1 and hits[0][:2] == (branch,b"24" if kind == 2 else b"61"), "wrong emission")
    require(payload.count(b"EIDOLON_TRIAL_PROMOTED") == (2 if faulty else 3), "promotion count")
    require(stats["wr_operations"] > 0 and payload.count(b"EIDOLON_GENERATION_HANDOFF reboot") == (5 if faulty else 6),
            "guest did not carry out its own handoffs")
    stable = disk.read_bytes()
    start = (IMAGE+SPAN)*SECTOR
    pool, _ = capture_pool(stable[start:start+n])  # generation 4 occupies slot 1
    require(pool != bytes([0xcc])*POOL and sha(pool).hex().encode() == hits[0][2], "persisted code mismatch")
    data = stable[sector_range(STATE+1)]
    require(data[10] == kind and data[112:144] == sha(pool), "image/state code digest disagreement")
    recipe = bytes((ord('X'),ord('O'),ord('R'),ord('6'),ord('4'),1,64,kind,0,0,0,0))
    key = sha(recipe).hex().encode()
    require(data[80:112].hex().encode() == key, "wrong native recipe key")
    disassemble(args, args.build_dir / "serial" / f"native-{case}.bin", pool, kind, faulty)

    if faulty:
        require(PROVEN not in payload and REJECT+b" kind="+branch in payload and
                b"reason=native-oracle" in payload and
                b"EIDOLON_NATIVE_SKIP rejected key="+key in payload and
                b"EIDOLON_RECIPE_IDLE gen=03" in payload, "bad arithmetic was not rolled back")
    else:
        require(payload.count(PROVEN+b" kind="+branch+b" cases=9 bytes-per-call=64") == 2 and
                REJECT not in payload and b"EIDOLON_RECIPE_IDLE gen=04" in payload,
                "generated code did not execute in both trial and confirmed boot")
    ledger(stable, [(1, XOR_AVX2 if kind==2 else XOR_SCALAR), (1, CAP_AVX2 if kind==2 else CAP_SCALAR),
                    (2 if faulty else 1, key)])
    again, counters = boot(args, code, variables, disk, root, case+"-cold", cpu, **kwargs)
    idle(stable,disk,again,counters,case+"-cold")
    require((b"EIDOLON_NATIVE_SKIP rejected key="+key in again if faulty else PROVEN in again)
            and not EMIT.search(again), "cold boot unexpectedly produced new code")
    print(case + (": semantic oracle rejected emitted OR; watchdog rollback, cold no retry"
                  if faulty else f": emitted {int(hits[0][1],16)} native bytes; trial, confirmed and cold boot passed"),
          flush=True)


    if kind == 2 and not faulty:
        # Same already-specialized disk, but AVX2 is now absent. The current
        # image must boot without calling its stale AVX2 pool and re-specialize.
        again, counters = boot(args, code, variables, disk, root, "avx2-removed", "Haswell,-avx2", **kwargs)
        require(b"EIDOLON_RECIPE_IDLE gen=06 cpu=scalar" in again and
                again.count(PROVEN+b" kind=scalar") == 2 and PROVEN+b" kind=avx2" not in again and
                [h[0] for h in EMIT.findall(again)] == [b"scalar"] and
                again.count(b"EIDOLON_TRIAL_PROMOTED") == 2 and counters["wr_operations"] > 0,
                "a persisted AVX2 image did not safely re-specialize on downgraded CPU")
        downgraded = disk.read_bytes()
        new_pool, _ = capture_pool(downgraded[start:start+n])
        disassemble(args, args.build_dir/"serial/native-downgraded.bin", new_pool, 1, False)
        new_key = sha(recipe[:7]+b"\x01"+recipe[8:]).hex().encode()
        ledger(downgraded, [(1, XOR_AVX2), (1, CAP_AVX2), (1, key), (1, XOR_SCALAR), (1, new_key)])
        again, counters = boot(args, code, variables, disk, root, "avx2-removed-cold", "Haswell,-avx2", **kwargs)
        idle(downgraded, disk, again, counters, "rewritten-scalar-cold")
        require(PROVEN+b" kind=scalar" in again, "downgraded scalar code was not reused")
        print("same learned disk after AVX2 removal: gated old code, emitted scalar and booted it", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--objdump", default=os.environ.get("OBJDUMP","objdump"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=42)
    args = p.parse_args()
    seed = (args.build_dir/"native-seed/BOOTX64.EFI").read_bytes()
    require(capture_pool(seed)[0] == bytes([0xcc])*POOL and len(seed)<SPAN*SECTOR,
            "seed already contains code in the writable-on-disk pool")
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="e24-") as tmp:
        root = Path(tmp)
        verify(args, code, variables, root, seed, "scalar", "Haswell,-avx2", 1)
        verify(args, code, variables, root, seed, "avx2", "Haswell", 2)
        verify(args, code, variables, root, seed, "bad-or", "Haswell", 2, faulty=1)


if __name__ == "__main__":
    main()
