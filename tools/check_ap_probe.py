#!/usr/bin/env python3
"""Run the resident AP bootstrap after ExitBootServices on Q35."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import tempfile

from check_boot import firmware
from check_guest_worker import Serial, command
from check_trial import require


def exercise(args, code, variables, n):
    with tempfile.TemporaryDirectory(prefix="eid-ap-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        with disk.open("wb") as stream:
            stream.truncate(8 * 1024 * 1024)
        cmd = command(args, code, variables, root / "vm", disk, 512)
        cmd[cmd.index("-smp") + 1] = str(n)
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as vm:
            try:
                payload = Serial(vm).wait(b"EIDOLON_PCI_DONE")
            finally:
                vm.kill()
                vm.wait(timeout=5)
        overall = f"EIDOLON_AP_PROBE expected={n:02x} online={n:02x}".encode()
        work = re.findall(rb"EIDOLON_AP_WORK apic=([0-9a-f]{2})", payload)
        require(overall in payload and b"EIDOLON_AP_REFUSED" not in payload and
                len(work) == len(set(work)) == n - 1, f"CPU count {n}: {payload[-5000:]!r}")
        if n>1:
            require(b"EIDOLON_AP_SHOOTDOWN stopped flushed remapped" in payload,
                    f"CPU count {n}: shootdown failed: {payload[-5000:]!r}")
        require(payload.find(b"EIDOLON_KERNEL_OK") < payload.find(overall), "firmware reported the AP result")
        print(f"Q35 {n} vCPU: {n-1} distinct APs ran a private-stack test after ExitBootServices PASS", flush=True)


def exercise_smt(args, code, variables):
    with tempfile.TemporaryDirectory(prefix="eid-smt-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        from mkefs import build_image
        disk.write_bytes(build_image(blocks=256, files={}, stable_ids=True))
        args.cpu = "max,vendor=GenuineIntel"
        args.selector = "guest-native-smp-probe"
        cmd = command(args, code, variables, root / "vm", disk, 512)
        cmd[cmd.index("-smp") + 1] = "4,sockets=1,cores=2,threads=2"
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as vm:
            try:
                s = Serial(vm)
                prompt = b"eidolon> "
                s.wait(prompt)
                s.command("pool show", prompt, b"EIDOLON_POOL_CORES usable=04")
                s.command("pool dedicated 1 2", prompt, b"EIDOLON_POOL_REFUSED")
                s.command("pool dedicated 1 8", prompt, b"EIDOLON_POOL_REFUSED")
                s.command("pool dedicated 1 4 isolated", prompt, b"EIDOLON_POOL_CHANGED dedicated")
            finally:
                vm.kill()
                vm.wait(timeout=5)
        print("Q35 two SMT cores: BSP siblings reserved, second core offered as one unit PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--smt", action="store_true")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    args.selector = "ap-probe"
    args.cpu = "max"
    code, variables = firmware()
    if args.smt:
        exercise_smt(args, code, variables)
        return
    with ThreadPoolExecutor(max_workers=3) as pool:
        for future in [pool.submit(exercise, args, code, variables, n) for n in (1, 2, 4)]:
            future.result()
    exercise(args, code, variables, 16)


if __name__ == "__main__":
    main()
