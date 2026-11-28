#!/usr/bin/env python3
"""Resumable Q35 package gate, with one durable PASS receipt per test stage."""
import argparse
from contextlib import suppress
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile

from check_boot import firmware
from check_guest_package_codecs import lz4

ROOT = Path(__file__).resolve().parent.parent
NATIVE_SUITES = ("health", "modules", "deps", "objects", "codecs", "recode", "inspect")
STAGES = (*NATIVE_SUITES, "handoff-512", "handoff-4096")


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def fingerprint(args):
    code, variables = firmware()
    return {
        "machine": args.machine,
        "fault_profile": args.fault_profile,
        "efi_native": sha(args.build_dir/"guest-native-source/BOOTX64.EFI"),
        "efi_compat": sha(args.build_dir/"guest-package-recode/BOOTX64.EFI"),
        "host_codec": sha(args.build_dir/"host/object-codec.so"),
        "firmware": [sha(code), sha(variables)],
        "qemu_binary_or_launcher": sha(Path(args.qemu)),
        "qemu_version": subprocess.check_output([args.qemu, "--version"], text=True, timeout=10),
        "liblz4_version": lz4().LZ4_versionNumber(),
        "python_version": sys.version,
        "harness": {p.name: sha(p) for p in sorted((ROOT/"tools").glob("*.py"))},
    }


def stage_command(args, stage):
    base = [sys.executable, "-u"]
    if stage.startswith("handoff-"):
        base += [str(ROOT/"tools/check_guest_package_handoff.py"), "--only", stage.split("-")[1]]
    else:
        base += [str(ROOT/f"tools/check_guest_package_{stage}.py"), "--native"]
        if args.fault_profile and stage in ("health", "objects", "recode", "codecs"):
            base += ["--timer-test" if stage == "codecs" else "--power-cut"]
    return base + ["--machine", args.machine, "--build-dir", str(args.build_dir), "--qemu", args.qemu]


def reusable(receipt, log, key):
    try:
        record = json.loads(receipt.read_text())
        return record == {"fingerprint": key, "log_sha256": sha(log)}
    except (OSError, ValueError):
        return False


def save_receipt(path, record):
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as f:
        temp = Path(f.name)
        try:
            json.dump(record, f, sort_keys=True)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
            os.replace(temp, path)
            fd = os.open(path.parent, os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        finally:
            temp.unlink(missing_ok=True)


def run_stage(directory, stage, key, argv, unchanged=lambda: True):
    receipt, log = (directory/f"{stage}.{ext}" for ext in ("pass.json", "log"))
    if reusable(receipt, log, key):
        print(f"REUSE {stage}: verified prior PASS", flush=True)
        return
    receipt.unlink(missing_ok=True)
    print(f"RUN {stage}", flush=True)
    # An orphaned subprocess after a hard stop can only write to its
    # abandoned attempt file, never to the resumed stage's verified log.
    with tempfile.NamedTemporaryFile(dir=directory, prefix=f".{stage}-", suffix=".log", delete=False) as f:
        attempt = Path(f.name)
        with subprocess.Popen(argv, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT,
                              start_new_session=True) as p:
            try:
                if p.wait(timeout=300):
                    raise RuntimeError(f"exit status {p.returncode}")
            except BaseException:
                with suppress(ProcessLookupError):
                    os.killpg(p.pid, signal.SIGKILL)
                p.wait()
                print(f"STOP {stage}: no PASS receipt; see {attempt}", file=sys.stderr, flush=True)
                raise
        f.flush()
        os.fsync(f.fileno())
    if not unchanged():
        raise RuntimeError(f"inputs changed while running {stage}; no PASS receipt; see {attempt}")
    os.replace(attempt, log)
    save_receipt(receipt, {"fingerprint": key, "log_sha256": sha(log)})
    print(log.read_text(errors="replace").rstrip(), flush=True)
    print(f"PASS {stage}: checkpoint saved", flush=True)


def interrupted(signum, _frame):
    raise KeyboardInterrupt(f"signal {signum}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--state-dir", type=Path)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--fault-profile", action="store_true")
    p.add_argument("--stage", choices=STAGES, action="append")
    args = p.parse_args()
    args.build_dir = args.build_dir.resolve()
    state = (args.state_dir or args.build_dir/"native-package-gate").resolve()
    qemu = shutil.which(args.qemu)
    if not qemu:
        p.error("QEMU executable not found")
    # Preserve launcher basename: the bundled shim dispatches by argv[0].
    args.qemu = os.path.abspath(qemu)
    state.mkdir(parents=True, exist_ok=True)
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGHUP, interrupted)
    try:
        with (state/".lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            inputs = fingerprint(args)
            for stage in args.stage or STAGES:
                cmd = stage_command(args, stage)
                key = hashlib.sha256(json.dumps([inputs, stage, cmd], sort_keys=True).encode()).hexdigest()
                run_stage(state, stage, key, cmd, lambda: fingerprint(args) == inputs)
    except KeyboardInterrupt as e:
        p.exit(130, f"Package gate interrupted: {e or 'keyboard interrupt'}\n")
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as e:
        p.exit(1, f"Package gate stopped: {e}\n")


if __name__ == "__main__":
    main()
