#!/usr/bin/env python3
"""Where an image's mediated-instruction candidates are, and what they are.

For each ELF: every candidate start the guard scan finds (tools/guard_scan.py),
classified by the instruction it would begin, whether a linear disassembly of
the executable segment (GNU objdump) decodes an instruction there (a real
instruction) or not (a byte pattern inside another instruction), the function
holding it (from the symbol table) and its page. Then the residual set: which
starts still need a scan-based mechanism (debug registers or stepping) once the
machine's own controls are counted:

- cpuid: none needed where CPUID faulting is on;
- xgetbv: index 0 already reads the contract's XCR0 (the kernel sets XCR0 to
  it); only index 1 (XINUSE) varies, and only where the CPU has XGETBV1;
- rdpid: reads IA32_TSC_AUX, which the kernel can hold at a constant;
- xbegin: only where RTM is present and cannot be turned off;
- rdrand, rdseed: always, where the CPU has them.

The machine-control column is analysis for docs/cpu-mediation-study.md, not
something the kernel does yet.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from guard_scan import scan  # noqa: E402

PAGE: int = 4096
INSN: re.Pattern[str] = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$")
SYMBOL: re.Pattern[str] = re.compile(r"^([0-9a-f]+) [tTwW] (\S+)$")


@dataclass(frozen=True)
class Start:
    address: int
    kind: str
    real: bool
    function: str


def segments(path: Path) -> list[tuple[int, int, int]]:
    """(vaddr, offset, filesz) of each executable PT_LOAD."""
    out: str = subprocess.run(
        ["readelf", "-lW", str(path)], capture_output=True, text=True, check=True
    ).stdout
    found: list[tuple[int, int, int]] = []
    for line in out.splitlines():
        parts: list[str] = line.split()
        if parts and parts[0] == "LOAD" and "E" in parts[6:-1]:
            found.append((int(parts[2], 16), int(parts[1], 16), int(parts[4], 16)))
    return found


def boundaries(path: Path) -> dict[int, str]:
    """Instruction start -> mnemonic text, from a linear sweep of .text and
    any other executable section."""
    out: str = subprocess.run(
        ["objdump", "-d", "-M", "att", "--no-show-raw-insn", "-w", str(path)],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    found: dict[int, str] = {}
    for line in out.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+(.*)$", line)
        if m:
            found[int(m.group(1), 16)] = m.group(2).strip()
    return found


def functions(path: Path) -> list[tuple[int, str]]:
    out: str = subprocess.run(
        ["nm", "-n", str(path)], capture_output=True, text=True, check=False
    ).stdout
    found: list[tuple[int, str]] = []
    for line in out.splitlines():
        m = SYMBOL.match(line)
        if m:
            found.append((int(m.group(1), 16), m.group(2)))
    return found


def owner(table: list[tuple[int, str]], address: int) -> str:
    best: str = "?"
    for at, name in table:
        if at > address:
            break
        best = name
    return best


def kind_at(image: bytes, offset: int) -> str:
    """The candidate instruction beginning at file offset, after prefixes."""
    i: int = offset
    while i < len(image) and image[i] in PREFIXES and i - offset < 15:
        i += 1
    b: bytes = image[i : i + 3]
    if b[:2] == b"\x0f\xa2":
        return "cpuid"
    if b == b"\x0f\x01\xd0":
        return "xgetbv"
    if b[:2] == b"\xc7\xf8":
        return "xbegin"
    if len(b) == 3 and b[:2] == b"\x0f\xc7" and b[2] >> 6 == 3:
        reg: int = (b[2] >> 3) & 7
        if reg == 6:
            return "rdrand"
        if reg == 7:
            return "rdpid" if offset < i and image[i - 1] == 0xF3 else "rdseed"
    return "other"


PREFIXES: frozenset[int] = frozenset(
    [0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3, *range(0x40, 0x50)]
)


def survey(path: Path) -> list[Start]:
    image: bytes = path.read_bytes()
    result = scan(image)
    segs = segments(path)
    real = boundaries(path)
    table = functions(path)
    starts: list[Start] = []
    for address in result.starts:
        offset: int = next(
            (off + address - va for va, off, size in segs if va <= address < va + size), -1
        )
        kind: str = kind_at(image, offset) if offset >= 0 else "other"
        starts.append(Start(address, kind, address in real, owner(table, address)))
    return starts


def residual(starts: list[Start], faulting: bool, xgetbv1: bool, rtm: bool) -> list[Start]:
    keep: set[str] = {"rdrand", "rdseed"}
    if not faulting:
        keep.add("cpuid")
    if xgetbv1:
        keep.add("xgetbv")
    if rtm:
        keep.add("xbegin")
    return [s for s in starts if s.kind in keep]


def report(path: Path) -> None:
    starts = survey(path)
    pages: dict[int, list[Start]] = defaultdict(list)
    for s in starts:
        pages[s.address // PAGE * PAGE].append(s)
    kinds = Counter((s.kind, s.real) for s in starts)
    print(f"{path.name}: {len(starts)} starts on {len(pages)} pages")
    for (kind, real), n in sorted(kinds.items()):
        print(f"  {kind:7} {'instruction' if real else 'inside another'}: {n}")
    for page, here in sorted(pages.items()):
        names = sorted({s.function for s in here})
        shown = ", ".join(f"{s.kind}{'' if s.real else '*'}" for s in here)
        print(f"  page {page:#x}: {shown}  [{', '.join(names[:4])}]")
    for label, faulting, xgetbv1, rtm in (
        ("TCG (no faulting, no XGETBV1, no RTM)", False, False, False),
        ("CPUID faulting, no XGETBV1, no RTM", True, False, False),
        ("CPUID faulting, XGETBV1, RTM", True, True, True),
    ):
        left = residual(starts, faulting, xgetbv1, rtm)
        left_pages = {s.address // PAGE for s in left}
        print(f"  residual, {label}: {len(left)} starts on {len(left_pages)} pages")


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("images", type=Path, nargs="+")
    for path in p.parse_args().images:
        report(path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
