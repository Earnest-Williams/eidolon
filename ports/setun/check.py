"""Cross-check the same finished FT-1 tape in two external Setun cores."""
import argparse
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic

from pack import build

C_REV = "efbc1c56ba9c3cca116fb5bf0e2f82d12b5b5a51"
PY_REV = "d8887c9a4cd1c64c509d5e37c73339d3ae9d0cf9"
START_MARK = b"[ Start Setun-1958 ]"
NINE_SCALE = 3**9


def assert_pin(repo, commit, paths):
    cmd = ["git", "-C", str(repo)]
    head = subprocess.check_output(cmd + ["rev-parse", "HEAD"], text=True).strip()
    if head != commit:
        raise ValueError(f"expected emulator revision {commit}")
    subprocess.run(cmd + ["diff", "--quiet", "HEAD", "--", *paths], check=True)


def c_run(binary, tape):
    with TemporaryDirectory(prefix="eidolon-setun-") as tmp:
        wd = Path(tmp)
        for sub in ("ptr1", "ptr2", "ptp1", "tty1", "drum", "script"):
            (wd / sub).mkdir()
        (wd / "ptr1/paper.txt").write_bytes(tape)
        (wd / "ptr2/paper.txt").touch()
        (wd / "script/script.sst").touch()
        master, slave = pty.openpty()
        trace = b""
        try:
            with subprocess.Popen([str(binary)], cwd=wd, stdin=subprocess.PIPE,
                                  stdout=slave, stderr=slave) as proc:
                os.close(slave)
                slave = None
                try:
                    proc.stdin.write(b"prn 1\nbegin\n")
                    proc.stdin.flush()
                    limit = monotonic() + 5
                    while monotonic() < limit and len(trace) < 65536:
                        if not select.select([master], [], [], max(0, limit-monotonic()))[0]:
                            break
                        trace += os.read(master, 4096)
                        if b"<STOP>" in trace and re.search(rb"MB +: .*?\(5\)", trace):
                            break
                finally:
                    proc.terminate()
                    proc.wait(timeout=2)
        finally:
            os.close(master)
            if slave is not None:
                os.close(slave)
    out = trace.decode("utf-8", errors="replace").replace("\r", "")
    r = re.search(r"^ +R +: .*?\((-?\d+)\)", out, re.M)
    c = re.search(r"^ +C +: .*?\((-?\d+)\)", out, re.M)
    if not r or not c or START_MARK not in trace or b"<STOP>" not in trace:
        raise AssertionError(f"C emulator did not complete tape boot:\n{out}")
    return int(r[1]), int(c[1]), bool(re.search(r"^SETUN PASS$", out, re.M))


def python_run(root, tape, variant):
    sys.path.insert(0, str(root / "reference"))
    from setun1958 import cpu, loader, machine, trs
    m = machine.Setun()
    m.reset()
    m.ptr1 = tape.decode("ascii").splitlines()
    read, pos = loader.load_commands_from_tape(m, m.ptr1, trs.smtr("0---0"))
    assert read == 54 and pos == 270
    m._ptr1_pos = pos
    m.C = trs.smtr("0000+")
    m.tty.russian_latin_sw = 1
    visited = []
    for _ in range(30):
        visited.append(trs.trs2digit(m.C))
        result = cpu.step(m)
        if result != machine.OK:
            break
    assert result == machine.STOP, (variant, visited, result)
    drum_zone = trs.trs2digit(m.MB)
    assert drum_zone == 5
    assert (any(v < -40 for v in visited)) == (variant in ("stock", "oracle"))
    if variant == "stock":
        # Guest's STORE ran on the relocated zone, not on the stage 0 code.
        from pack import address
        assert trs.trs2digit(m.ld_fram(trs.smtr(address(-1, 22)))) == -7
    return trs.trs2digit(m.R), trs.trs2digit(m.C), "SETUN PASS" in m.tty.text(), len(visited)


def main():
    ap = argparse.ArgumentParser()
    for name in ("source", "tape", "c_repo", "py_repo"):
        ap.add_argument(name, type=Path)
    a = ap.parse_args()
    c_repo, py_repo = a.c_repo.resolve(), a.py_repo.resolve()
    assert_pin(c_repo, C_REV, ["setun1958_vm.c", "command.c", "setun1958_vm.h", "command.h"])
    assert_pin(py_repo, PY_REV, ["reference"])
    with TemporaryDirectory(prefix="eidolon-setun-negative-") as tmp:
        for variant in ("stock", "short", "marker", "oracle"):
            if variant == "stock":
                tape = a.tape.read_bytes()
            else:
                dest = Path(tmp) / variant
                build(a.source.read_text(), dest, variant)
                tape = (dest / "ptr1/paper.txt").read_bytes()
            r, c, printed = c_run(c_repo / "setun1958emu", tape)
            pr, pc, pp, n = python_run(py_repo, tape, variant)
            assert (r, c, printed) == (pr, pc, pp), (variant, (r,c,printed), (pr,pc,pp))
            assert r == (NINE_SCALE if variant == "stock" else -NINE_SCALE)
            assert printed == (variant == "stock")
            print(f"{variant}: C and Python agree; R={r:+}, C={c:+}, {n} steps; "
                  + ("SETUN PASS" if printed else "no pass output"))


if __name__ == "__main__":
    main()
