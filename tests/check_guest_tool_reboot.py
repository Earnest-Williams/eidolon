"""A guest reboot inside one QEMU session keeps the host adapter and its
COM2 pipes. Tool requests after the reboot must still be answered, and a
late result from before the reboot must not answer a new request.

Uses the real adapter (tools/model_host.py --tools) with requests the
host refuses as not-offered, so no sandbox is needed.
"""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from check_boot import firmware
from check_guest_host_tools import LUB, ROOT, invoke
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096), default=512)
    args = parser.parse_args()
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-l4-reboot-") as temp:
        root = Path(temp)
        config = root/"host.json"
        config.write_text(json.dumps({"host": "test-linux", "tools": {
            "lub-test": {"repo": str(ROOT), "pin": LUB, "profiles": ["fixed-point"], "max_seconds": 30}}}))
        disk = root/"disk.raw"
        disk.write_bytes(build_image(FIRST+256, {"/work/tool": (args.build_dir/"guest/tool-probe.elf").read_bytes()},
                                     stable_ids=True))
        pipe = root/"com2"
        for suffix in (".in", ".out"):
            os.mkfifo(str(pipe)+suffix, 0o600)
        args.qemu_extra = ["-serial", f"pipe:{pipe}"]
        transcript = root/"l4-reboot"
        argv = [sys.executable, "tools/model_host.py", "--pipe", str(pipe), "--port", "1",
                "--model", "unused", "--tools", str(config)]
        with boot(args, code, variables, transcript, disk, args.sector, transcript.name) as serial:
            with (transcript/"adapter.log").open("wb") as log, \
                 subprocess.Popen(argv, cwd=ROOT, stderr=log) as host:
                try:
                    for _ in range(3):
                        invoke(serial, "lub-test", LUB, "unknown", "not-offered", seconds=8)
                    serial.command("reboot", TOP, b"EIDOLON_GUEST_READY")
                    # Same adapter, same pipes, fresh guest.
                    invoke(serial, "lub-test", LUB, "unknown", "not-offered", seconds=8)
                except Exception:
                    sys.stderr.write((transcript/"adapter.log").read_text())
                    raise
                finally:
                    host.terminate()
                    host.wait(timeout=5)
    print(f"Q35 host tools {args.sector}: requests after an in-place reboot are answered PASS", flush=True)


if __name__ == "__main__":
    main()
