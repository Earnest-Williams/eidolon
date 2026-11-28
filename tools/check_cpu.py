#!/usr/bin/env python3
"""Boot and verify guest-advertised AVX2, OS state, and executed dispatch."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from check_boot import DONE, OK, firmware

PROFILE = rb"^EIDOLON_CPU_PROFILE max_basic=([0-9a-f]{8}) xsave=([01]) avx=([01]) avx2=([01]) xcr0_supported_low=([0-9a-f]{8}) aes=([01])\r?$"
GATE = rb"^EIDOLON_CPU_GATE permit=([01]) owned_xcr0=([0-9a-f]{16}) ready=([01]) reason=([a-z0-9-]+)\r?$"
DISPATCH = rb"^EIDOLON_CPU_DISPATCH path=(scalar|avx2) blocks=([0-9a-f]{2}) restored=([01]) bytes=([0-9a-f]+)\r?$"
CASES = (
    ("cpu-masked", "cpu-on", "max,-avx2", False, True, False, b"cpu-feature-missing"),
    ("cpu-policy-off", "cpu-off", "max", True, False, False, b"disabled-by-kernel-policy"),
    ("cpu-enabled", "cpu-on", "max", True, True, True, b"ready"),
    ("cpu-normal-boot", "boot", "max", True, None, None, None),
)


def record(regex, body):
    hits = list(re.finditer(regex, body, re.MULTILINE))
    if len(hits) != 1:
        raise ValueError(f"expected one record for {regex!r}, found {len(hits)}")
    return hits[0]


def oracle():
    return b"\x5a" + bytes(
        ((17 * i + 3) ^ ((i * i + 91) ^ (i >> 1))) & 255 for i in range(103)
    ) + b"\xa5"


def validate(blob, advertised, permit, vector, reason):
    ok, done, profile = (record(r, blob) for r in (OK, DONE, PROFILE))
    if not ok.end() <= profile.start() < done.start():
        raise ValueError("CPU profile did not run after handoff and before PCI completion")
    leaf, xsave, avx, avx2, supported, _aes = profile.groups()
    if (int(leaf, 16) < 13 or xsave != b"1" or avx != b"1"
            or int(avx2) != int(advertised) or int(supported, 16) & 6 != 6):
        raise ValueError("guest reported unexpected CPUID features")
    if permit is None:
        if b"EIDOLON_CPU_GATE" in blob or b"EIDOLON_CPU_DISPATCH" in blob:
            raise ValueError("regular boot ran fixture-only code")
        return "inventory only"
    gate, dispatch = (record(r, blob) for r in (GATE, DISPATCH))
    if not profile.end() < gate.start() < dispatch.start() < done.start():
        raise ValueError("unexpected gate or dispatch order")
    wanted, xcr0, ready, why = gate.groups()
    path, blocks, restored, output = dispatch.groups()
    if (int(wanted) != int(permit) or int(ready) != int(vector) or why != reason
            or (int(xcr0, 16) & 6 != (6 if vector else 0))
            or path != (b"avx2" if vector else b"scalar")
            or int(blocks, 16) != (3 if vector else 0) or restored != b"1"):
        raise ValueError("OS state, selected path, vector block count, or restore disagreed")
    data = bytes.fromhex(output.decode("ascii"))
    if data != oracle():
        raise ValueError("guest output or boundary canaries differ from independent oracle")
    return f"{path.decode()} blocks={int(blocks, 16)} output_sha256={hashlib.sha256(data).hexdigest()}"


def disassembly(args):
    def dump(obj):
        return subprocess.check_output([args.objdump, "-d", "--no-show-raw-insn", str(obj)], text=True)

    def instructions(code):
        return re.findall(r"^\s*[\da-f]+:\s+([a-z][\w.]*)\s*([^\n]*)", code, re.MULTILINE)

    evidence = []
    for variant in ("boot", "cpu-on", "cpu-off", "trial-selector", "trial-old", "trial-new"):
        folder = args.build_dir / variant
        objs = sorted(folder.glob("*.obj"))
        if not objs:
            raise ValueError(f"no baseline objects in {folder}")
        for obj in objs:
            code = dump(obj)
            insns = instructions(code)
            if not insns:
                raise ValueError(f"no decoded instructions in {obj}")
            if obj.name == "cpu_avx2.obj":
                if variant not in ("cpu-on", "cpu-off") or not any(
                    name == "vpxor" and "%ymm0" in operands for name, operands in insns
                ):
                    raise ValueError(f"no expected AVX2 YMM vpxor in {obj}")
                linked = instructions(dump(folder / "BOOTX64.EFI"))
                if not any(name == "vpxor" and "%ymm0" in operands for name, operands in linked):
                    raise ValueError(f"no expected AVX2 YMM vpxor in final {variant} EFI")
                evidence.append(f"{variant}/cpu_avx2.obj and final PE: " + code.split("<cpu_avx2_xor32>:")[-1].strip())
            elif any(name.startswith("v") for name, _ in insns):
                raise ValueError(f"unexpected vector-prefix mnemonic in baseline object {obj}")
            elif variant in ("boot", "trial-selector", "trial-old", "trial-new") and any(
                name == "xsetbv" for name, _ in insns
            ):
                raise ValueError(f"XCR0 programming leaked into regular boot/recovery: {obj}")
    if len(evidence) != 2:
        raise ValueError("missing specialized objects")
    return "\n\n".join(evidence) + "\n"


def boot(args, case, code, var_template):
    name, variant, model, *expected = case
    with tempfile.TemporaryDirectory(prefix="eidolon-cpu-") as d:
        root = Path(d)
        boot_dir = root / "esp" / "EFI" / "BOOT"
        boot_dir.mkdir(parents=True)
        shutil.copyfile(args.build_dir / variant / "BOOTX64.EFI", boot_dir / "BOOTX64.EFI")
        variables = root / "vars.fd"
        shutil.copyfile(var_template, variables)
        serial, err = root / "serial.log", root / "stderr.txt"
        qemu = [
            args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", model,
            "-smp", "1", "-m", "512", "-nodefaults", "-display", "none",
            "-monitor", "none", "-nic", "none", "-no-reboot", "-serial", f"file:{serial}",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
            "-drive", f"if=none,id=boot,format=raw,readonly=on,file=fat:{root / 'esp'}",
            "-device", "virtio-blk-pci,drive=boot,disable-legacy=on,bootindex=1,bus=pcie.0,addr=0x03",
        ]
        with err.open("wb") as stderr:
            p = subprocess.Popen(qemu, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=stderr)
            try:
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline and p.poll() is None:
                    if serial.exists() and re.search(DONE, serial.read_bytes(), re.MULTILINE):
                        break
                    time.sleep(0.05)
            finally:
                if p.poll() is None:
                    p.terminate()
                    try:
                        p.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        p.wait()
        blob = serial.read_bytes() if serial.exists() else b""
        (args.logs / f"{name}.log").write_bytes(blob)
        try:
            summary = validate(blob, *expected)
        except ValueError as error:
            raise RuntimeError(f"{name}: {error}\nQEMU stderr: {err.read_text(errors='replace')}\nSerial: {blob[-4000:]!r}") from error
        return f"{name} ({model}): {summary}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--objdump", default=os.environ.get("OBJDUMP", "objdump"))
    parser.add_argument("--timeout", type=float, default=35)
    args = parser.parse_args()
    args.logs = args.build_dir / "cpu-evidence"
    args.logs.mkdir(parents=True, exist_ok=True)
    code, variables = firmware()
    (args.logs / "avx2-disassembly.txt").write_text(disassembly(args))
    summaries = []
    for case in CASES:
        summary = boot(args, case, code, variables)
        print(summary, flush=True)
        summaries.append(summary)
    version = subprocess.check_output([args.qemu, "--version"], text=True).splitlines()[0]
    (args.logs / "results.txt").write_text(f"{version}; {args.machine}; TCG; 1 vCPU\n" + "\n".join(summaries) + "\n")


if __name__ == "__main__":
    main()
