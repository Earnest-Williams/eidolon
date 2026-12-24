#!/usr/bin/env python3
"""Run the KVM validation of replay R4.3 on this host and write a report.

KVM validation, not bare-metal validation (docs/hardware-testing.md): it
runs Eidolon as a KVM guest, where KVM itself emulates CPUID faulting for
any guest vendor. A pass shows that the kernel turns faulting on, routes
the fault to the policy and answers from the profile; it says nothing
about a physical CPU's faulting, which only a bare-metal boot shows.

For each CPU model it runs tools/check_guest_guard.py with --both
--require-fault --accel kvm: the guard-only kernel, then the default one,
which must report cpuid_trap=fault and must have answered cpuid through
the fault. A run in which only the guard answered fails.

The report (JSON) names the host, its kernel, QEMU, the Eidolon commit and
each model's result, with the full log beside it, so it can be kept as
evidence (docs/validation/).
"""

from __future__ import annotations

import argparse
import datetime as dt
import getpass
import os
import platform
import re
import subprocess
import sys
from pathlib import Path

import orjson

ROOT: Path = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from check_boot import firmware  # noqa: E402

BUILD: tuple[str, ...] = (
    "guest-native-smp-probe/BOOTX64.EFI",
    "guest-native-smp-guard/BOOTX64.EFI",
    "guest/guard-cpuid.elf",
    "guest/guard-rand.elf",
    "guest/guard-tsx.elf",
    "guest/guard-overflow.elf",
    "guest/guard-clean.elf",
    "guest/guard-manyrand.elf",
    "guest/guard-step.elf",
    "guest/launch-user.elf",
)
CONTRACT: re.Pattern[str] = re.compile(r"EIDOLON_MACHINE_CONTRACT [^\r\n]*")


class Unready(Exception):
    """A prerequisite of the run is missing."""


def cpuinfo() -> dict[str, str]:
    text: str = Path("/proc/cpuinfo").read_text(errors="replace")
    first: str = text.split("\n\n", 1)[0]
    fields: dict[str, str] = {}
    for line in first.splitlines():
        key, sep, value = line.partition(":")
        if sep:
            fields[key.strip()] = value.strip()
    flags: set[str] = set(fields.get("flags", "").split())
    return {
        "vendor": fields.get("vendor_id", "?"),
        "model": fields.get("model name", "?"),
        "family": fields.get("cpu family", "?"),
        "model_number": fields.get("model", "?"),
        "virtualization": "svm" if "svm" in flags else "vmx" if "vmx" in flags else "none",
    }


def output(command: list[str]) -> str:
    result: subprocess.CompletedProcess[str] = subprocess.run(
        command, capture_output=True, text=True, timeout=60, check=False
    )
    return (result.stdout or result.stderr).strip()


def prerequisites(qemu: str) -> dict[str, str]:
    kvm: Path = Path("/dev/kvm")
    if not kvm.exists():
        raise Unready("/dev/kvm is missing: enable virtualization in the firmware, load kvm")
    if not os.access(kvm, os.R_OK | os.W_OK):
        raise Unready(
            f"/dev/kvm is not readable and writable by {getpass.getuser()}: join group kvm"
        )
    version: str = output([qemu, "--version"]).splitlines()[0]
    accels: str = output([qemu, "-accel", "help"])
    if "kvm" not in accels.split():
        raise Unready(f"{qemu} was built without KVM: {accels!r}")
    code, variables = firmware()
    return {"qemu": version, "ovmf_code": str(code), "ovmf_vars": str(variables)}


def commit() -> str:
    head: str = output(["git", "-C", str(ROOT), "rev-parse", "HEAD"])
    dirty: str = output(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"])
    return head + ("-dirty" if dirty else "")


GUEST_MARKER: re.Pattern[str] = re.compile(r"EIDOLON_[A-Z0-9_]+[^\\\r\n']*")


def failure(text: str, lines: list[str]) -> str:
    """The guest's own account of a failure where it gave one (its last
    markers, from the serial text the checker quotes), not QEMU's last
    warning."""
    markers: list[str] = GUEST_MARKER.findall(text)
    probe: list[str] = [m for m in markers if m.startswith("EIDOLON_BROKER_PROBE_FAIL")]
    if probe:
        return probe[-1]
    if "missing serial" in text and not markers and "BdsDxe" not in text:
        return "firmware stall: no BdsDxe line, the guest never started (intermittent under KVM)"
    if markers and "missing serial" in text:
        return "guest stopped after: " + " | ".join(markers[-3:])
    return lines[-1] if lines else "no output"


def run_model(
    cpu: str, build_dir: Path, machine: str, qemu: str, log: Path, timeout: int
) -> dict[str, object]:
    command: list[str] = [
        sys.executable,
        str(ROOT / "tools" / "check_guest_guard.py"),
        "--machine",
        machine,
        "--build-dir",
        str(build_dir),
        "--qemu",
        qemu,
        "--accel",
        "kvm",
        "--cpu",
        cpu,
        "--both",
        "--require-fault",
    ]
    started: float = dt.datetime.now().timestamp()
    try:
        result: subprocess.CompletedProcess[str] = subprocess.run(
            command, capture_output=True, text=True, timeout=timeout, check=False
        )
        text: str = result.stdout + result.stderr
        passed: bool = result.returncode == 0
    except subprocess.TimeoutExpired as e:
        parts: list[str] = [
            x.decode(errors="replace") if isinstance(x, bytes) else x
            for x in (e.stdout, e.stderr)
            if x
        ]
        text = "".join(parts) + f"\ntimed out after {timeout} s"
        passed = False
    log.write_text(text)
    lines: list[str] = text.splitlines()
    summary: list[str] = [x for x in lines if x.startswith("R4")]
    return {
        "cpu": cpu,
        "passed": passed,
        "seconds": round(dt.datetime.now().timestamp() - started, 1),
        "summary": summary,
        "failure": None if passed else failure(text, lines),
        "log": str(log),
    }


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    p.add_argument(
        "--cpu",
        action="append",
        help="QEMU CPU model (repeatable). Default: host, and Haswell for a guest that "
        "reports GenuineIntel on any host",
    )
    p.add_argument("--build-dir", type=Path, default=ROOT / "out-kvm")
    p.add_argument("--report-dir", type=Path, default=ROOT / "out-kvm" / "validation")
    p.add_argument("--machine", default="pc-q35-7.2")
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--timeout", type=int, default=1800, help="seconds per CPU model")
    p.add_argument("--skip-build", action="store_true")
    args = p.parse_args()
    cpus: list[str] = args.cpu or ["host", "Haswell"]
    try:
        tools: dict[str, str] = prerequisites(args.qemu)
    except (Unready, ValueError) as e:
        print(f"KVM validation cannot run: {e}", file=sys.stderr)
        return 2
    if not args.skip_build:
        targets: list[str] = [str(args.build_dir / t) for t in BUILD]
        build: subprocess.CompletedProcess[str] = subprocess.run(
            [
                "make",
                "-C",
                str(ROOT),
                f"OUT={args.build_dir}",
                f"PYTHON={sys.executable}",
                *targets,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if build.returncode != 0:
            print(build.stdout[-4000:] + build.stderr[-4000:], file=sys.stderr)
            return 2
    stamp: str = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    report_dir: Path = args.report_dir / stamp
    report_dir.mkdir(parents=True, exist_ok=True)
    results: list[dict[str, object]] = []
    for cpu in cpus:
        print(f"KVM validation: {cpu} ...", flush=True)
        r = run_model(
            cpu, args.build_dir, args.machine, args.qemu, report_dir / f"{cpu}.log", args.timeout
        )
        summary: object = r["summary"]
        last: str = summary[-1] if isinstance(summary, list) and summary else ""
        print(f"  {'PASS' if r['passed'] else 'FAIL'}: {r['failure'] or last}")
        results.append(r)
    report: dict[str, object] = {
        "kind": "kvm",
        "what": "replay R4.3: CPUID faulting under KVM (not bare metal)",
        "date": stamp,
        "eidolon": commit(),
        "host": {
            **cpuinfo(),
            "kernel": platform.release(),
            "distribution": output(["sh", "-c", ". /etc/os-release && echo $PRETTY_NAME"]),
        },
        "tools": tools,
        "machine": args.machine,
        "results": results,
        "passed": all(bool(r["passed"]) for r in results),
    }
    path: Path = report_dir / "report.json"
    path.write_bytes(orjson.dumps(report, option=orjson.OPT_INDENT_2 | orjson.OPT_SORT_KEYS))
    print(f"report: {path}")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
