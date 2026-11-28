#!/usr/bin/env python3
"""Prove generation, QEMU execution, workload-specific selection, and cold reuse."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from assemble_catalog import canonical, sha, store
from check_boot import DONE, OK, firmware
from check_cpu import record
from check_trial import require
from tune_xor import BASELINE, SHAPES, assemble, cache_path, candidates, choose, label, observed

HOLDOUT = "Skylake-Client-v2"
MASKED = HOLDOUT + ",-avx2"
SAMPLE = rb"^EIDOLON_TUNE_SAMPLES shape=(short|bulk) ticks=([0-9a-f,]+)\r?$"
ACCEPT = rb"^EIDOLON_TUNE_OK variant=(w[0-9]+u[0-9]+) digest=([0-9a-f]{16})\r?$"
REPLAY = rb"^EIDOLON_TUNE_REPLAY shape=(short|bulk) variant=(w[0-9]+u[0-9]+) digest=([0-9a-f]{16})\r?$"
DENY = rb"^EIDOLON_TUNE_REFUSE reason=cpu-feature-missing\r?$"


def boot(args, image, cpu, name, mode=None):
    with tempfile.TemporaryDirectory(prefix="eidolon-tune-") as directory:
        root = Path(directory)
        path = root / "esp/EFI/BOOT/BOOTX64.EFI"
        path.parent.mkdir(parents=True)
        shutil.copyfile(image, path)
        log, variables = root / "serial.log", root / "vars.fd"
        shutil.copyfile(args.variables, variables)
        qemu = [
            args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", cpu,
            "-icount", "shift=0,align=off,sleep=off", "-smp", "1", "-m", "512",
            "-nodefaults", "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
            "-serial", f"file:{log}",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={args.code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
            "-drive", f"if=none,id=boot,format=raw,readonly=on,file=fat:{root / 'esp'}",
            "-device", "virtio-blk-pci,drive=boot,disable-legacy=on,bootindex=1,bus=pcie.0,addr=0x03",
        ]
        if mode:
            config = root / "mode"
            config.write_bytes(mode.encode("ascii"))
            qemu.extend(("-fw_cfg", f"name=opt/eidolon/tune-mode,file={config}"))
        with (root / "stderr").open("wb") as err:
            p = subprocess.Popen(qemu, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=err)
            try:
                deadline = time.monotonic() + args.timeout
                while p.poll() is None and time.monotonic() < deadline:
                    if log.exists() and re.search(DONE, log.read_bytes(), re.M):
                        break
                    time.sleep(.05)
            finally:
                if p.poll() is None:
                    p.terminate()
                    try:
                        p.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        p.wait()
        data = log.read_bytes() if log.exists() else b""
        store(args.logs / (name + ".log"), data)
        require(re.search(OK, data, re.M) and re.search(DONE, data, re.M),
                f"{name}: incomplete guest\n{(root / 'stderr').read_text(errors='replace')}\n{data[-2500:]!r}")
        return data


def oracle(cases=None):
    value = 14695981039346656037
    if cases is None:
        cases = enumerate((0, 1, 7, 15, 31, 32, 33, 63, 64, 95, 129, 257, 8191, 8213), 11)
    for k, n in cases:
        for i in range(n):
            a = i * 17 + k * 29 + 3
            b = (i*i + 91 + k*7) ^ (i >> 1)
            value = ((value ^ ((a ^ b) & 255)) * 1099511628211) & ((1 << 64)-1)
    return f"{value:016x}".encode()


def measure(data, name):
    done = record(ACCEPT, data)
    require(done.groups() == (name.encode(), oracle()), "output disagrees with independent host oracle")
    rows = re.findall(SAMPLE, data, re.M)
    require([work for work, _ in rows] == [b"short", b"bulk"], "missing or duplicate measurements")
    return {work.decode(): [int(x, 16) for x in ticks.split(b",")] for work, ticks in rows}


def audit(args, path, width, unroll):
    obj = path.parent / "cpu_avx2.obj"
    decoded = subprocess.check_output([args.objdump, "-d", "--no-show-raw-insn", str(obj)], text=True)
    pe = subprocess.check_output([args.objdump, "-d", "--no-show-raw-insn", str(path)], text=True)
    if width == 32:
        require(len(re.findall(r"\bvpxor\b[^\n]*%ymm0", decoded)) == unroll and
                len(re.findall(r"\bvpxor\b[^\n]*%ymm0", pe)) == unroll, "wrong emitted YMM count")
    else:
        require(not re.search(r"^\s*[\da-f]+:\s+(?:v[a-z][a-z0-9]*|xsetbv)\b", decoded, re.M)
                and not re.search(r"^\s*[\da-f]+:\s+v[a-z][a-z0-9]*\b", pe, re.M),
                "vector instruction in scalar variant")
    store(args.logs / (label((width, unroll)) + ".disassembly.txt"), decoded.encode())


def key(args, signature, shape):
    version = subprocess.check_output([args.qemu, "--version"], text=True).splitlines()[0]
    files = ("Makefile", "src/tune.c", "src/cpu.c", "src/cpu.h", "src/entry.S", "tools/tune_xor.py", "tools/check_tune.py")
    return {
        "cpu_observed": signature, "machine": args.machine, "engine": version + " TCG icount shift=0",
        "firmware": [sha(p.read_bytes()) for p in (args.code, args.variables)],
        "workload": SHAPES[shape], "shape": shape,
        "operation_version": sha(b"".join(Path(f).read_bytes() for f in files)),
    }


def cache_write(cache, tuning_key, choice, pe):
    path = cache_path(cache, tuning_key["shape"])
    digest = sha(pe)
    store(cache / "artifacts" / (digest + ".efi"), pe)
    store(path, canonical({"key": tuning_key, "choice": choice, "digest": digest}))


def cache_read(cache, tuning_key):
    path = cache_path(cache, tuning_key["shape"])
    if not path.exists():
        return None
    entry = json.loads(path.read_text())
    if entry["key"] != tuning_key:
        return None
    digest = entry["digest"]
    if not re.fullmatch(r"[a-f0-9]{64}", digest):
        raise ValueError("invalid cached digest")
    image = cache / "artifacts" / (digest + ".efi")
    if not image.is_file() or sha(image.read_bytes()) != digest:
        raise ValueError("cached image digest mismatch")
    allowed = {label(params) for params in candidates(True)}
    if entry["choice"] not in allowed:
        raise ValueError("unknown cached variant")
    return image, entry["choice"]


def policy_cases():
    base = label(BASELINE)
    fast = label((32, 1))
    clean = {base: [100, 101, 100, 102, 100], fast: [60, 61, 59, 60, 62]}
    require(choose(clean) == (fast, "measured-win"), "policy ignored clear win")
    require(choose({**clean, fast: [51, 70, 108, 67, 60]}) == (base, "no-clear-win"), "policy chose through noise")
    require(choose({**clean, fast: [100]*5}) == (base, "no-clear-win"), "policy broke a tie")
    require(choose(clean, max_search_ticks=500) == (base, "budget"), "policy ignored cap")
    require(choose(clean, expected_batches=1) == (base, "no-payback"), "policy ignored payback")


def replay(args, image, selected, shape, identity, name):
    data = boot(args, image, HOLDOUT, name, mode=shape[0])
    require(observed(data) == identity, "CPU changed on replay")
    row = record(REPLAY, data)
    require(row.groups() == (shape.encode(), selected.encode(), oracle([(71, SHAPES[shape]["bytes"])]))
            and not re.search(SAMPLE, data, re.M), "cold replay did not run only the selected operation")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    cli.add_argument("--objdump", default=os.environ.get("OBJDUMP", "objdump"))
    cli.add_argument("--machine", required=True)
    cli.add_argument("--build-dir", type=Path, required=True)
    cli.add_argument("--timeout", type=float, default=45)
    cli.add_argument("--replay-only", choices=tuple(SHAPES))
    args = cli.parse_args()
    args.code, args.variables = firmware()
    args.logs = args.build_dir / "tune-evidence"
    args.logs.mkdir(parents=True, exist_ok=True)
    discovery = args.build_dir / "boot/BOOTX64.EFI"
    if args.replay_only:
        shape = args.replay_only
        identity = observed(boot(args, discovery, HOLDOUT, "cold-discover-" + shape))
        cached = cache_read(args.build_dir / "tune-cache", key(args, identity[0], shape))
        require(cached is not None, "no compatible cached choice; run check-tune to train")
        image, selected = cached
        replay(args, image, selected, shape, identity, "cold-replay-" + shape)
        print(f"{shape}: cached {selected} verified without compilation or measurements")
        return
    policy_cases()
    identity, avx2 = observed(boot(args, discovery, HOLDOUT, "discover"))
    masked_id, masked = observed(boot(args, discovery, MASKED, "discover-masked"))
    require(avx2 and not masked and identity != masked_id, "held-out CPU did not report expected capabilities")
    eligible = tuple(candidates(avx2))
    require(len(eligible) == 5 and all(w != 32 for w, _ in candidates(masked)),
            "capability filter failed")
    artifacts, samples = {}, {k: {} for k in SHAPES}
    root = args.build_dir / "tune-build"
    for width, unroll in eligible:
        variant = label((width, unroll))
        path = assemble(root, (width, unroll))
        artifacts[variant] = path
        audit(args, path, width, unroll)
        data = boot(args, path, HOLDOUT, variant, mode="t")
        require(observed(data) == (identity, avx2), "training CPU changed")
        for shape, vals in measure(data, variant).items():
            samples[shape][variant] = vals
    require(len({sha(path.read_bytes()) for path in artifacts.values()}) == len(eligible), "duplicate images")
    store(args.logs / "samples.json", canonical(samples))

    # Build and then reload workstation-persistent bytes. Keep the corruption
    # test separate so it cannot destroy an approved cache.
    with tempfile.TemporaryDirectory(prefix="eidolon-replay-") as directory:
        cache = Path(directory)
        decisions = {}
        for shape in SHAPES:
            tuning_key = key(args, identity, shape)
            require(cache_read(cache, tuning_key) is None, "untrained workload unexpectedly hit cache")
            name, reason = choose(samples[shape])
            cache_write(cache, tuning_key, name, artifacts[name].read_bytes())
            reloaded, selected = cache_read(cache, tuning_key)
            require(selected == name, "cold cache returned wrong choice")
            replay(args, reloaded, selected, shape, (identity, avx2), "replay-" + shape)
            require(cache_read(cache, key(args, masked_id, shape)) is None, "CPU change reused timing result")
            decisions[shape] = {"choice": name, "reason": reason, "digest": sha(reloaded.read_bytes())}
            print(f"{shape}: {name} ({reason}); cold boot reused the exact compiled artifact without timing", flush=True)
        vector_shape = next((shape for shape in SHAPES if decisions[shape]["choice"].startswith("w32")), None)
        vector = cache_read(cache, key(args, identity, vector_shape))[0] if vector_shape else artifacts[label((32, 4))]
        denied = boot(args, vector, MASKED, "masked-vector-refusal", mode="b")
        record(DENY, denied)
        require(not re.search(SAMPLE, denied, re.M) and not re.search(REPLAY, denied, re.M)
                and not re.search(ACCEPT, denied, re.M), "guest ran an incompatible candidate")
        baseline = label(BASELINE)
        data = boot(args, artifacts[baseline], MASKED, "masked-baseline", mode="t")
        require(observed(data) == (masked_id, False), "masked fallback CPU changed")
        measure(data, baseline)
        for shape in SHAPES:
            entry = cache_path(cache, shape)
            image, name = cache_read(cache, key(args, identity, shape))
            cache_write(args.build_dir / "tune-cache", key(args, identity, shape), name, image.read_bytes())
            store(args.logs / f"cache-{shape}.json", entry.read_bytes())
        bad, _ = cache_read(cache, key(args, identity, "short"))
        bad.write_bytes(bad.read_bytes() + b"x")
        try:
            cache_read(cache, key(args, identity, "short"))
        except ValueError:
            pass
        else:
            raise RuntimeError("cache accepted altered artifact")
    store(args.logs / "decisions.json", canonical(decisions))
    print("tune: five generated kernels; held-out oracle and canaries; policy guards, cold reuse and mask refusal PASS")


if __name__ == "__main__":
    main()
