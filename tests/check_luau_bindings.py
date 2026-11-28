#!/usr/bin/env python3
"""Cross-input binding parity in the hosted and compatibility REPLs."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import build_image

PROMPT = b"eid> "
LINES = (
    'do assert(_G == nil) end',
    'x = 4; function read_x() return x end',
    'do assert(read_x() == 4) end',
    'x = 71',
    'do assert(read_x() == 71) end',
    'function lower() return string.lower("OLD") end',
    'do assert(lower() == "old") end',
    'string = { lower = function() return "replacement" end }',
    'do assert(lower() == "replacement") end',
    'print("binding parity OK")',
)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    args.build_dir = args.build_dir.resolve()
    args.selector = "guest-package-recode"
    args.memory = 512
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid61-bindings-") as tmp:
        root = Path(tmp)
        image = root / "test.raw"
        initial = build_image(192, {"/work/keep": b"baseline"}, ["/work"], recycle_pins=True)
        image.write_bytes(initial)
        hosted = subprocess.run(
            [args.build_dir / "host/eid", "--image", image, "repl"],
            input=("\n".join((*LINES, ":quit")) + "\n").encode(),
            capture_output=True, timeout=20, check=True,
        )
        if hosted.stdout != b"binding parity OK\n" or hosted.stderr:
            raise AssertionError((hosted.stdout, hosted.stderr))
        print("Hosted Luau: closure rebinding, library shadowing, hidden _G PASS", flush=True)
        for sector in (512, 4096):
            with boot(args, code, variables, root / str(sector), image, sector, "m61-bindings") as s:
                s.command("eid", PROMPT, b"EIDOLON_LUAU_READY")
                for line in LINES[:-1]:
                    if s.command(line, PROMPT) != PROMPT:
                        raise AssertionError(f"Unexpected interpreter output: {line}")
                s.command(LINES[-1], PROMPT, b"binding parity OK")
                s.command(":quit", TOP, b"EIDOLON_GUEST_EXIT no sealed draft")
            print(f"Q35 compatibility Luau {sector}: closure rebinding, library shadowing, hidden _G PASS", flush=True)
        if image.read_bytes() != initial:
            raise AssertionError("Read-only REPL session modified the test disk")


if __name__ == "__main__":
    main()
