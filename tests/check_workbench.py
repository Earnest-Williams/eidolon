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


def require(ok: bool, why: str) -> None:
    if not ok:
        raise RuntimeError(why)


def bench(state: Path, accel: str, *args: str, ok: bool = True) -> str:
    cmd: list[str] = [sys.executable, str(TOOL), "--state", str(state), "--accel", accel, *args]
    run: subprocess.CompletedProcess[str] = subprocess.run(
        cmd, capture_output=True, text=True, timeout=900, check=False
    )
    text: str = run.stdout + run.stderr
    print(f"$ workbench {' '.join(args)}\n{text.rstrip()}", flush=True)
    require((run.returncode == 0) == ok, f"workbench {' '.join(args)}: exit {run.returncode}")
    return text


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
        out = bench(state, a.accel, "run", "hello")
        require(
            "workbench: sum of squares 1..10 is 385" in out and "reason=exit" in out,
            "the kept program did not run on a later boot",
        )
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
        "boot, ls and export (byte-identical to the Linux-hosted lub1) PASS",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
