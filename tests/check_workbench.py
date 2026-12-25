#!/usr/bin/env python3
"""The workbench as a user drives it (docs/workbench.md, W1 and W2).

Each step is one `tools/workbench.py` command, so one cold boot of the same
persistent volume: init with lub1, import two sources, build a bad one
(refused, with lub1's diagnostic and its line), build a good one and keep
it, run it on a later boot, list the volume and export the kept program,
whose bytes must equal the Linux-hosted lub1's output for the same source.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT: Path = Path(__file__).resolve().parents[1]
TOOL: Path = ROOT / "tools" / "workbench.py"
HELLO: bytes = b"""--!lub
systems function square(x: i64): i64
    return x*x
end
systems function main(): i32
    local n: i64 = 0
    local i: i64 = 1
    while i <= 10 do
        n = n+square(i)
        i = i+1
    end
    if n ~= 385 then return 1 end
    sys_write(1, "workbench: sum of squares 1..10 is 385\\n")
    return 0
end
"""
BAD: bytes = b"--!lub\nsystems function main(): i32\n    return unknown_name\nend\n"
# U5: both read grants (descriptors 0 and 3) copied to the write grant,
# then 4,096-byte writes until the kernel's 248 KiB draft is full.
IO: bytes = b"""--!lub
systems static buffer: [4096]u8 = {..zero}
systems function copy(fd: i32): i64
    local total: i64 = 0
    while true do
        local n: i64 = sys_read(fd, buffer:view())
        if n < 0 then return -1 end
        if n == 0 then return total end
        if sys_write(1, buffer:sub(0, n)) ~= n then return -1 end
        total = total+n
    end
    return total
end
systems function main(): i32
    if copy(0) ~= 12000 then return 1 end
    if copy(3) ~= 130 then return 2 end
    sys_write(2, "io: copied both inputs\\n")
    return 0
end
"""
FULL: bytes = b"""--!lub
systems static block: [4096]u8 = {..zero}
systems function main(): i32
    local i: i64 = 0
    while i < 4096 do
        block[i] = 120
        i = i+1
    end
    local written: i64 = 0
    while written < 300000 do
        if sys_write(1, block:view()) ~= 4096 then
            if written ~= 253952 then return 1 end
            sys_write(2, "full: refused at 248 KiB\\n")
            return 0
        end
        written = written+4096
    end
    return 2
end
"""
A_TEXT: bytes = b"".join(b"line %05d of the first input\n" % i for i in range(400))
B_TEXT: bytes = b"second input\n" * 10


def require(ok: bool, why: str) -> None:
    if not ok:
        raise RuntimeError(why)


def bench(state: Path, accel: str, *args: str, ok: bool = True, stdout_only: bool = False) -> str:
    cmd: list[str] = [sys.executable, str(TOOL), "--state", str(state), "--accel", accel, *args]
    run: subprocess.CompletedProcess[str] = subprocess.run(
        cmd, capture_output=True, text=True, timeout=900, check=False
    )
    text: str = run.stdout + run.stderr
    print(f"$ workbench {' '.join(args)}\n{text.rstrip()}", flush=True)
    require((run.returncode == 0) == ok, f"workbench {' '.join(args)}: exit {run.returncode}")
    # Program output is on stdout; stderr has markers and diagnostics.
    return run.stdout if stdout_only else text


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--lub", type=Path, required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="tcg")
    a = p.parse_args()
    lub: Path = a.lub.resolve()
    with tempfile.TemporaryDirectory(prefix="eidolon-workbench-check-") as tmp:
        root: Path = Path(tmp)
        state: Path = root / "state"
        (root / "hello.lub").write_bytes(HELLO)
        (root / "bad.lub").write_bytes(BAD)
        (root / "io.lub").write_bytes(IO)
        (root / "full.lub").write_bytes(FULL)
        (root / "a.txt").write_bytes(A_TEXT)
        (root / "b.txt").write_bytes(B_TEXT)
        bench(state, a.accel, "init", "--lub", str(lub), "--build-dir", str(a.build_dir.resolve()))
        out: str = bench(state, a.accel, "import", str(root / "hello.lub"), str(root / "bad.lub"))
        require(out.count("EIDOLON_PUT_DONE") == 2, "import did not publish both files")
        out = bench(state, a.accel, "build", "/work/src/bad.lub", "bad", ok=False)
        require(
            "lub1: invalid or unsupported source at byte" in out and "/work/src/bad.lub:4:" in out,
            "a refused build did not show lub1's diagnostic and its line",
        )
        out = bench(state, a.accel, "build", "/work/src/hello.lub", "hello")
        require("EIDOLON_HANDOFF_KEPT path=/work/bin/hello.elf" in out, "the build was not kept")
        out = bench(state, a.accel, "run", "hello", stdout_only=True)
        require(
            "workbench: sum of squares 1..10 is 385" in out,
            "the kept program did not run on a later boot",
        )
        # U5: two inputs in, a file out (streamed, then committed).
        out = bench(
            state,
            a.accel,
            "import",
            str(root / "io.lub"),
            str(root / "full.lub"),
            str(root / "a.txt"),
            str(root / "b.txt"),
        )
        require(out.count("EIDOLON_PUT_DONE") == 4, "import did not publish the U5 files")
        for name in ("io", "full"):
            bench(state, a.accel, "build", f"/work/src/{name}.lub", name)
        out = bench(
            state,
            a.accel,
            "run",
            "io",
            "--grant",
            "/work/src/a.txt",
            "--grant",
            "/work/src/b.txt",
            "--output",
            "/work/out/io.txt",
        )
        require(
            "io: copied both inputs" in out and "EIDOLON_GUEST_PUBLISHED" in out,
            "the program's output file was not written and committed",
        )
        out = bench(state, a.accel, "run", "full", "--output", "/work/out/full.txt")
        require("full: refused at 248 KiB" in out, "writing past 248 KiB was not refused")
        copied: Path = root / "io.txt"
        bench(state, a.accel, "export", "/work/out/io.txt", str(copied))
        require(copied.read_bytes() == A_TEXT + B_TEXT, "the output file is not both inputs")
        full: Path = root / "full.txt"
        bench(state, a.accel, "export", "/work/out/full.txt", str(full))
        require(full.read_bytes() == b"x" * 253952, "the full file is not 248 KiB of x")
        listing: str = bench(state, a.accel, "ls")
        require(
            "/work/bin/hello.elf" in listing and "/work/bin/hello.elf.manifest" in listing,
            "ls does not show the kept program and its manifest",
        )
        require("/work/bin/bad.elf" not in listing, "a refused build left a program")
        exported: Path = root / "hello.elf"
        bench(state, a.accel, "export", "/work/bin/hello.elf", str(exported))
        host: Path = root / "lub1-eidolon"
        subprocess.run(
            ["sh", str(lub / "tools/build_lub1_eidolon.sh"), str(host)],
            cwd=lub,
            check=True,
            capture_output=True,
            env=os.environ,
        )
        linux: bytes = subprocess.run(
            [str(host)], input=HELLO, capture_output=True, check=True
        ).stdout
        require(
            exported.read_bytes() == linux,
            "the program built in Eidolon differs from the Linux-hosted build",
        )
    print(
        "workbench: import, a refused build with its line, build and keep, run after a cold "
        "boot, two inputs to a streamed and committed output file, writes refused past "
        "248 KiB, ls and export (byte-identical to the Linux-hosted lub1) PASS",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
