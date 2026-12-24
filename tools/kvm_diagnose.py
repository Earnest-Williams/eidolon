#!/usr/bin/env python3
"""Find which part of boot fails under KVM, in one run on the host.

The first KVM run (23 December 2026, AMD Ryzen 5 5600X, QEMU 11.1) stopped
at EIDOLON_GUEST_SETUP_FAIL: the storage broker's first probe failed after
the kernel had turned CPUID faulting on and run the R4.4 boot probes. This
boots a small matrix that separates the candidate causes, each for at most
--timeout seconds, and writes a JSON report with each boot's last markers
and the broker's EIDOLON_BROKER_PROBE_FAIL line (vector, rip, error, cr2):

- guest-native-smp-probe, the default kernel, at 1, 2 and 4 vCPUs;
- guest-native-smp-guard, the same kernel with CPUID faulting left off;
- guest-native-smp-noprobe, the default kernel without the boot probes;
- guest-native-source, the single-processor reference image.

Each under -cpu host, and the default kernel also under Haswell and under
TCG, so a KVM-only failure shows as one.
"""

from __future__ import annotations

import argparse
import os
import re
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import orjson

ROOT: Path = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from check_boot import firmware  # noqa: E402
from check_guest_worker import command  # noqa: E402
from mkefs import build_image  # noqa: E402

IMAGES: tuple[str, ...] = (
    "guest-native-smp-probe",
    "guest-native-smp-guard",
    "guest-native-smp-noprobe",
    "guest-native-source",
)
# (image, accel, cpu, vCPUs)
MATRIX: tuple[tuple[str, str, str, int], ...] = (
    ("guest-native-smp-probe", "kvm", "host", 1),
    ("guest-native-smp-probe", "kvm", "host", 2),
    ("guest-native-smp-probe", "kvm", "host", 4),
    ("guest-native-smp-probe", "kvm", "Haswell", 2),
    ("guest-native-smp-guard", "kvm", "host", 2),
    ("guest-native-smp-noprobe", "kvm", "host", 2),
    ("guest-native-source", "kvm", "host", 1),
    ("guest-native-smp-probe", "tcg", "Haswell", 2),
)
PROMPT: bytes = b"eidolon> "
FAIL: bytes = b"EIDOLON_GUEST_SETUP_FAIL"
MARKER: re.Pattern[bytes] = re.compile(rb"EIDOLON_[A-Z0-9_]+[^\r\n]*")


def one(
    build_dir: Path,
    code: Path,
    variables: Path,
    image: str,
    accel: str,
    cpu: str,
    smp: int,
    qemu: str,
    machine: str,
    timeout: float,
    logs: Path,
    tag: str = "",
    firmware_log: bool = False,
) -> dict[str, object]:
    ns = argparse.Namespace(
        build_dir=build_dir,
        selector=image,
        qemu=qemu,
        machine=machine,
        accel=accel,
        cpu=cpu,
        smp=smp,
        memory=512,
    )
    name: str = f"{image}-{accel}-{cpu}-smp{smp}{tag}"
    with tempfile.TemporaryDirectory(prefix="eidolon-kvmdiag-") as tmp:
        root: Path = Path(tmp)
        disk: Path = root / "state.raw"
        disk.write_bytes(build_image(64, {"/work/x": b"x"}, stable_ids=True))
        cmd: list[str] = command(ns, code, variables, root / "vm", disk, 512)
        if firmware_log:
            # OVMF's debug port: a hang before the first BdsDxe line (seen
            # intermittently under KVM) leaves its last words here.
            cmd += [
                "-debugcon",
                f"file:{logs / (name + '.ovmf.log')}",
                "-global",
                "isa-debugcon.iobase=0x402",
            ]
        log: bytearray = bytearray()
        began: float = time.monotonic()
        outcome: str = "timeout"
        with (root / "stderr").open("w+") as err, subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err
        ) as vm:
            assert vm.stdout is not None
            try:
                while time.monotonic() - began < timeout:
                    ready, _, _ = select.select([vm.stdout], [], [], 0.2)
                    if ready:
                        chunk: bytes = os.read(vm.stdout.fileno(), 8192)
                        if not chunk:
                            outcome = "qemu-exited"
                            break
                        log.extend(chunk)
                    if PROMPT in log:
                        outcome = "prompt"
                        break
                    if FAIL in log:
                        time.sleep(0.5)
                        outcome = "setup-fail"
                        break
            finally:
                vm.kill()
                vm.wait()
            err.seek(0)
            stderr: str = err.read().strip()
    (logs / f"{name}.log").write_bytes(bytes(log))
    markers: list[str] = [m.decode(errors="replace") for m in MARKER.findall(bytes(log))]
    probe: list[str] = [m for m in markers if m.startswith("EIDOLON_BROKER_PROBE_FAIL")]
    scan: list[str] = [m for m in markers if m.startswith("EIDOLON_MACHINE_SCAN")]
    contract: list[str] = [m for m in markers if m.startswith("EIDOLON_MACHINE_CONTRACT")]
    crash: list[str] = [m for m in markers if "CRASH" in m or "FAULT" in m]
    stale: list[str] = [m for m in markers if m.startswith("EIDOLON_TIMER_STALE")]
    # The last text before a hang that printed no guest marker: firmware
    # lines, ANSI screen control stripped.
    plain: str = re.sub(r"\x1b\[[0-9;=?]*[A-Za-z]", "", bytes(log).decode(errors="replace"))
    result: dict[str, object] = {
        "image": image,
        "accel": accel,
        "cpu": cpu,
        "smp": smp,
        "outcome": outcome,
        "seconds": round(time.monotonic() - began, 1),
        "contract": contract[-1] if contract else None,
        "scan": scan[-1] if scan else None,
        "broker_probe_fail": probe,
        "faults": crash[-5:],
        "timer_stale": stale,
        "log_bytes": len(log),
        "log_tail": plain[-400:] if not markers else None,
        "firmware_reached_bds": "BdsDxe" in plain,
        "last_markers": markers[-8:],
        "qemu_stderr": stderr[-2000:],
        "log": str(logs / f"{name}.log"),
    }
    note: str = probe[0] if probe else (f"stale={len(stale)}" if stale else "")
    print(f"{name:48} {outcome:11} {note}", flush=True)
    return result


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    p.add_argument("--build-dir", type=Path, default=ROOT / "build")
    p.add_argument("--machine", default="pc-q35-7.2")
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--timeout", type=float, default=60.0, help="seconds per boot")
    p.add_argument("--skip-build", action="store_true")
    p.add_argument("--no-tcg", action="store_true", help="skip the TCG comparison boot")
    p.add_argument("--report", type=Path, default=None)
    p.add_argument("--repeat", type=int, default=1, help="run the matrix this many times")
    p.add_argument(
        "--firmware-log", action="store_true", help="also capture OVMF's debug port per boot"
    )
    args = p.parse_args()
    if not args.skip_build:
        targets: list[str] = [str(args.build_dir / i / "BOOTX64.EFI") for i in IMAGES]
        built: subprocess.CompletedProcess[str] = subprocess.run(
            ["make", "-j", str(os.cpu_count() or 2), f"OUT={args.build_dir}", *targets],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if built.returncode:
            sys.stderr.write(built.stdout[-3000:] + built.stderr[-3000:])
            return 2
    code, variables = firmware()
    stamp: str = time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
    out: Path = args.build_dir / "kvm-diagnose" / stamp
    out.mkdir(parents=True, exist_ok=True)
    head: subprocess.CompletedProcess[str] = subprocess.run(
        ["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True, check=False
    )
    results: list[dict[str, object]] = []
    for round_ in range(args.repeat):
        for image, accel, cpu, smp in MATRIX:
            if accel == "tcg" and args.no_tcg:
                continue
            results.append(
                one(
                    args.build_dir,
                    code,
                    variables,
                    image,
                    accel,
                    cpu,
                    smp,
                    args.qemu,
                    args.machine,
                    args.timeout,
                    out,
                    f"-r{round_}" if args.repeat > 1 else "",
                    args.firmware_log,
                )
            )
    stalls: int = sum(
        1 for r in results if r["outcome"] == "timeout" and not r["firmware_reached_bds"]
    )
    print(f"firmware stalls (no BdsDxe line): {stalls} of {len(results)} boots")
    report: Path = args.report or out / "report.json"
    report.write_bytes(
        orjson.dumps(
            {"eidolon": head.stdout.strip(), "date": stamp, "boots": results},
            option=orjson.OPT_INDENT_2,
        )
    )
    print(f"report: {report}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
