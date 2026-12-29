#!/usr/bin/env python3
"""The workbench as a user drives it (docs/workbench.md, W1 through W3 and the W4 editor).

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
# U5: four independent cursors, direct directory entries and a bounded draft.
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
    if copy(4) ~= 130 or copy(5) ~= 12000 then return 3 end
    if sys_read(7, buffer:view()) ~= -1 then return 4 end
    if sys_read(6, buffer:sub(0, 95)) ~= -1 then return 5 end
    if sys_read(6, buffer:view()) ~= 96 then return 6 end
    if buffer[16] ~= 1 or buffer[20] ~= 5 or buffer[24] ~= 97 then return 7 end
    if sys_read(6, buffer:view()) ~= 96 or buffer[24] ~= 98 then return 8 end
    local i: i64 = 2
    while i < 6 do
        if sys_read(6, buffer:view()) ~= 96 then return 9 end
        i = i+1
    end
    if sys_read(6, buffer:view()) ~= 0 then return 10 end
    sys_write(2, "io: copied four inputs and listed src\\n")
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
    if sys_read(4, block:view()) ~= -1 or sys_read(6, block:view()) ~= -1 then return 3 end
    while written < 1052672 do
        if sys_write(1, block:view()) ~= 4096 then
            if written ~= 1048576 then return 1 end
            sys_write(2, "full: refused at 1 MiB\\n")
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


def check_editor(state: Path, accel: str, root: Path) -> None:
    sys.path.insert(0, str(ROOT / "tools"))
    import workbench as wb

    luau, edit, text = b"luau> ", b"edit> ", b"text> "
    args = argparse.Namespace(state=state, accel=accel)
    with wb.session(args) as s:
        s.command("eid", luau, b"SOURCE CPL3")
        s.command("sentinel=917; generation=fs.generation()", luau)
        s.command(":edit /work/out/full.txt", luau, b"file exceeds editor limit")
        s.command(":edit /work/src", luau, b"not a file")
        s.command('fs.begin(); fs.write("/work/private", "pre-existing")', luau)
        s.command(":edit /work/src/editor.luau", luau, b"cannot start a draft")
        s.command('assert(fs.read("/work/private")=="pre-existing"); fs.discard()', luau)
        s.command(":edit nodir/x.luau", luau, b"folder does not exist: nodir")
        s.command(":edit /work/src/editor.luau", edit, b"new file")
        s.command("a 0", text)
        s.command("print(41)", text)
        s.command(".", edit)
        s.command("c 1", text)
        s.command("print(42)", text)
        s.command(".", edit)
        s.command("p 1", edit, b"1  print(42)")
        s.command("w", luau, b"Editor draft sealed")
        s.command("assert(sentinel==917 and fs.generation()==generation)", luau)
        s.command(":run /work/src/editor.luau", luau, b"42\r\n")
        s.command(":quit", wb.TOP, b"DRAFT_READY")
        s.command("commit", wb.TOP, b"EIDOLON_GUEST_PUBLISHED")
        # Modify an existing file across mailbox boundaries; an abandoned
        # insertion and an unchanged save must not publish a generation.
        s.command("eid", luau, b"SOURCE CPL3")
        s.command("generation=fs.generation()", luau)
        s.command(":edit /work/src/a.txt", edit, b"400 lines")
        s.command("c 1", text)
        s.command("discard me", text)
        s.command(":cancel", edit)
        s.command("w", luau, b"Unchanged; nothing to seal")
        s.command("assert(fs.generation()==generation)", luau)
        s.command(":edit /work/src/a.txt", edit)
        s.command("c 1", text)
        s.command("changed first line", text)
        s.command(".", edit)
        s.command("d 2", edit)
        s.command("w", luau, b"Editor draft sealed")
        s.command(":quit", wb.TOP, b"DRAFT_READY")
        s.command("commit", wb.TOP, b"EIDOLON_GUEST_PUBLISHED")
    with wb.session(args) as s:
        s.command("eid", luau, b"SOURCE CPL3")
        s.command(":run /work/src/editor.luau", luau, b"42\r\n")
        s.command(":quit", wb.TOP, b"no sealed draft")
        # Write, fail, fix, save again beside other files, then publish.
        s.command("eid", luau, b"SOURCE CPL3")
        s.command(":edit src/fix.luau", edit, b"new file")
        s.command("a", text)
        s.command("print(6*7", text)
        s.command(".", edit)
        s.command("w", luau, b"Editor draft sealed")
        s.command(":run src/fix.luau", luau, b"Compile error")
        for i in range(7):
            s.command(f":edit src/big{i}.luau", edit, b"new file")
            s.command("a", text)
            for _ in range(8):
                s.command("-" * 200, text)
            s.command(".", edit)
            s.command("w", luau, b"Editor draft sealed")
        s.command(":edit src/ninth.luau", luau, b"already holds 8 files")
        s.command(":edit src/fix.luau", edit, b"1 lines")
        s.command("c 1", text)
        s.command("print(6*7)", text)
        s.command(".", edit)
        s.command("w", luau, b"Editor draft sealed")
        s.command(":run src/fix.luau", luau, b"42\r\n")
        s.command(":commit", b"publish? [y/N]")
        s.command("n", luau, b"not published")
        s.command(":edit src/fix.luau", edit)
        s.command("a", text)
        s.command("print(43)", text)
        s.command(".", edit)
        s.command("w", luau, b"Editor draft sealed")
        s.command(":commit", b"publish? [y/N]")
        s.command("y", luau, b"EIDOLON_GUEST_PUBLISHED")
        s.command(":quit", wb.TOP)
    for path, expected in (
        ("editor.luau", b"print(42)\n"),
        ("fix.luau", b"print(6*7)\nprint(43)\n"),
        ("big6.luau", (b"-" * 200 + b"\n") * 8),
        ("a.txt", b"changed first line\n" + b"".join(A_TEXT.splitlines(keepends=True)[2:])),
    ):
        dest = root / ("editor-" + path)
        bench(state, accel, "export", "/work/src/" + path, str(dest))
        require(dest.read_bytes() == expected, "editor cold bytes differ: " + path)
    print("W4: in-guest Luau editor; draft isolation, repeated saves, cancellation, multi-chunk save and cold bytes PASS", flush=True)


def check_full_draft(state: Path, accel: str, root: Path) -> None:
    """A draft that fills the 256 KiB window publishes, made without the editor."""
    sys.path.insert(0, str(ROOT / "tools"))
    import workbench as wb

    luau: bytes = b"luau> "
    names: str = '{"w", "x", "y", "z"}'
    s: wb.Serial
    with wb.session(argparse.Namespace(state=state, accel=accel)) as s:
        s.command("eid", luau, b"SOURCE CPL3")
        s.command("fs.begin()", luau)
        s.command(
            f"for _, c in {names} do local p = '/work/out/' .. c; fs.write(p, ''); "
            "for i = 0, 15 do fs.write_at(p, i * 4096, c:rep(4096)) end end",
            luau,
        )
        s.command("print(pcall(fs.write, '/work/out/over', 'x'))", luau, b"false")
        s.command("fs.seal()", luau)
        s.command(":commit", b"publish? [y/N]")
        s.command("y", luau, b"EIDOLON_GUEST_PUBLISHED")
        s.command(":quit", wb.TOP)
    name: str
    for name in "wxyz":
        dest: Path = root / ("full-" + name)
        bench(state, accel, "export", "/work/out/" + name, str(dest))
        require(
            dest.read_bytes() == name.encode() * 65536, "full draft bytes differ: " + name
        )
    print(
        "Full draft: 256 KiB without the editor publishes with exact cold bytes PASS",
        flush=True,
    )


def check_limits(state: Path, accel: str, root: Path) -> None:
    sys.path.insert(0, str(ROOT / "tools"))
    import workbench as wb

    original = bench(state, accel, "limits", "show")
    require("launch.time.maximum=60000" in original, "factory maximum")
    bench(state, accel, "limits", "set", "launch.time.maximum", "10s", ok=False)
    bench(state, accel, "limits", "set", "launch.time.maximum", "10s", "compiler.time", "8s")
    out = bench(state, accel, "run", "hello", "--time", "10001", ok=False)
    require("over-budget" in out, "lower ceiling did not survive reboot")
    bench(
        state, accel, "limits", "set", "launch.time.maximum", "2m",
        "compiler.time", "90s", "compiler.workspace", "80MiB", "replay.time.maximum", "3m",
    )
    fixture = root / "elapsed.elf"
    subprocess.run(
        [
            "cc", "-static", "-nostdlib", "-Wl,--build-id=none,-Ttext-segment=0x60000000,-z,noexecstack",
            str(ROOT / "tests/u6_elapsed.S"), "-o", str(fixture),
        ],
        check=True,
    )
    bench(state, accel, "import", str(fixture))
    bench(state, accel, "build", "/work/src/hello.lub", "longbuild", "--time", "110s")
    with wb.session(argparse.Namespace(state=state, accel=accel)) as s:
        active = wb.policy(s)
        require(active["compiler.time"] == 90000, "build override leaked")
        require(active["compiler.workspace"] == 80 << 20, "workspace did not persist")
        require(active["replay.time.maximum"] == 180000, "independent replay budget")
        for invalid in (
            "compiler.workspace 4097", "launch.time.maximum 18446744073710",
            "compiler.time 1s launch.memory.maximum 4KiB", "launch.time.default 0",
            "compiler.time 2s compiler.time 1s", "launch.time.maximum 18446744073709551615h",
        ):
            s.command("limits set " + invalid, wb.TOP, b"EIDOLON_LIMITS_REFUSED")
            require(wb.policy(s) == active, "partial policy update: " + invalid)
        too_many = ",".join(["file:/work/src/a.txt"] * 5)
        s.command(f"run --grant {too_many} /work/bin/hello.elf", wb.TOP, b"capability-not-granted")
        s.command("run --time 120001 /work/bin/hello.elf", wb.TOP, b"reason=over-budget")
        s.command("run --memory 528486401 /work/bin/hello.elf", wb.TOP, b"reason=over-budget")
        s.vm.stdin.write(b"run --grant clock --time 120000 /work/src/elapsed.elf\r")
        s.vm.stdin.flush()
        # On the SMP image the prompt returns when the job starts.
        out = wb.wait_result(s, (b"EIDOLON_LAUNCH_END", b"EIDOLON_LAUNCH_REFUSED"), 120000)
        out += wb.drain(s, 0.5)
        require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in out, repr(out[-1500:]))
        wb.policy(s, "set launch.time.maximum 6h")
        receipt = s.command("launch receipts", wb.TOP)
        expected = f"policy={active['revision']} requested-ms=120000 admitted-ms=120000"
        require(expected.encode() in receipt, repr(receipt))
    print("U6: policy, persistence, rejection, long launch and receipt PASS", flush=True)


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
        # U5: four inputs in, a file out (streamed, then committed).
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
            "--grant",
            "/work/src/b.txt",
            "--grant",
            "/work/src/a.txt",
            "--directory",
            "/work/src",
            "--output",
            "/work/out/io.txt",
        )
        require(
            "io: copied four inputs and listed src" in out and "EIDOLON_GUEST_PUBLISHED" in out,
            "the program's output file was not written and committed",
        )
        # Stop after the first input. A failed program must not replace
        # the previous successful output with its incomplete prefix.
        failed = bench(
            state, a.accel, "run", "io", "--grant", "/work/src/a.txt",
            "--output", "/work/out/io.txt", ok=False,
        )
        require("status=2 reason=exit" in failed and "EIDOLON_GUEST_PUBLISHED" not in failed,
                "failed copy published its prefix")
        out = bench(state, a.accel, "run", "full", "--output", "/work/out/full.txt")
        require("full: refused at 1 MiB" in out, "writing past 1 MiB was not refused")
        copied: Path = root / "io.txt"
        bench(state, a.accel, "export", "/work/out/io.txt", str(copied))
        require(copied.read_bytes() == A_TEXT + B_TEXT + B_TEXT + A_TEXT, "the output file is not four inputs")
        full: Path = root / "full.txt"
        bench(state, a.accel, "export", "/work/out/full.txt", str(full))
        require(full.read_bytes() == b"x" * 1048576, "the full file is not 1 MiB of x")
        listing: str = bench(state, a.accel, "ls")
        require(
            "/work/bin/hello.elf" in listing and "/work/bin/hello.elf.manifest" in listing,
            "ls does not show the kept program and its manifest",
        )
        require("/work/bin/bad.elf" not in listing, "a refused build left a program")
        exported: Path = root / "hello.elf"
        bench(state, a.accel, "export", "/work/bin/hello.elf", str(exported))
        check_editor(state, a.accel, root)
        check_full_draft(state, a.accel, root)
        check_limits(state, a.accel, root)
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
        "boot, four inputs to a streamed and committed output file, writes refused past "
        "1 MiB, ls and export (byte-identical to the Linux-hosted lub1) PASS",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
