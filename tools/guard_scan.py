#!/usr/bin/env python3
"""Classify a static ELF for the replay guard (R4), independently of the kernel.

A candidate is a byte sequence that decodes as cpuid (0F A2), xgetbv
(0F 01 D0), rdrand, rdseed or rdpid (0F C7 with a register ModRM and reg 6
or 7) or xbegin (C7 F8). Its instruction starts are its first byte and each earlier byte
for as long as those bytes are instruction prefixes. Every executable page
is scanned, file bytes and zero fill alike, in load order; bytes carry
across a page boundary only to the next page in memory. The image is clean
with no starts, guarded with at most four, and overflow otherwise. This is
the rule of guard_page in guest/runtime.c, written separately.

Where ring-3 cpuid faults (replay R4.3, --cpuid-faults) cpuid is not a
candidate, since the fault catches it wherever it is.
"""

import argparse
from dataclasses import dataclass
from pathlib import Path
import struct

PAGE = 4096
GUARD_SLOTS = 4
MAX_INSTRUCTION = 15
PREFIXES = frozenset(
    [0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3] + list(range(0x40, 0x50))
)


@dataclass(frozen=True)
class Scan:
    starts: tuple[int, ...]

    @property
    def kind(self) -> str:
        if not self.starts:
            return "clean"
        return "guarded" if len(self.starts) <= GUARD_SLOTS else "overflow"


def executable_pages(image: bytes) -> list[tuple[int, bytes]]:
    """(virtual address, bytes) for every executable page, in load order."""
    if image[:4] != b"\x7fELF" or image[4] != 2:
        raise ValueError("not an ELF64 image")
    phoff = struct.unpack_from("<Q", image, 32)[0]
    phnum = struct.unpack_from("<H", image, 56)[0]
    pages: list[tuple[int, bytes]] = []
    for i in range(phnum):
        kind, flags, offset, vaddr, _, filesz, memsz = struct.unpack_from(
            "<IIQQQQQ", image, phoff + 56 * i
        )
        if kind != 1 or not flags & 1:
            continue
        first = vaddr & ~(PAGE - 1)
        end = (vaddr + memsz + PAGE - 1) & ~(PAGE - 1)
        data = bytearray(end - first)
        data[vaddr - first : vaddr - first + filesz] = image[offset : offset + filesz]
        for at in range(first, end, PAGE):
            pages.append((at, bytes(data[at - first : at - first + PAGE])))
    return pages


CLASSES: tuple[str, ...] = ("cpuid", "xgetbv", "rdrand", "rdseed", "xbegin")


def scan(
    image: bytes, cpuid_faults: bool = False, classes: frozenset[str] = frozenset(CLASSES)
) -> Scan:
    """classes: the instruction classes this machine needs scanned (the
    EIDOLON_MACHINE_SCAN line), as guest/runtime.c's gu_rt_scan_classes."""
    starts: set[int] = set()
    pages = executable_pages(image)
    runs: list[tuple[int, bytearray]] = []
    for at, data in pages:
        if runs and runs[-1][0] + len(runs[-1][1]) == at:
            runs[-1][1].extend(data)
        else:
            runs.append((at, bytearray(data)))
    for base, code in runs:
        n = len(code)
        for i in range(n - 1):
            first = -1
            if code[i] == 0x0F and code[i + 1] == 0xA2:
                if not cpuid_faults and "cpuid" in classes:
                    first = i
            elif code[i] == 0x0F and code[i + 1] == 0xC7 and i + 2 < n:
                modrm = code[i + 2]
                reg = (modrm >> 3) & 7
                if modrm >> 6 == 3 and (
                    (reg == 6 and "rdrand" in classes) or (reg == 7 and "rdseed" in classes)
                ):
                    first = i
            elif code[i] == 0xC7 and code[i + 1] == 0xF8:
                if "xbegin" in classes:
                    first = i
            if first < 0 and code[i] == 0x0F and code[i + 1] == 0x01 and i + 2 < n:
                if code[i + 2] == 0xD0 and "xgetbv" in classes:
                    first = i
            if first < 0:
                continue
            starts.add(base + first)
            back = first - 1
            while back >= 0 and first - back < MAX_INSTRUCTION and code[back] in PREFIXES:
                starts.add(base + back)
                back -= 1
    return Scan(tuple(sorted(starts)))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path, nargs="+")
    parser.add_argument("--cpuid-faults", action="store_true", help="ring-3 cpuid faults")
    parser.add_argument(
        "--classes", default=",".join(CLASSES), help="classes to scan (EIDOLON_MACHINE_SCAN's scan=)"
    )
    args = parser.parse_args()
    for path in args.images:
        chosen = frozenset(c for c in args.classes.split(",") if c and c != "none")
        result = scan(path.read_bytes(), args.cpuid_faults, chosen)
        shown = " ".join(f"{s:x}" for s in result.starts[:8])
        print(f"{path}: {result.kind} starts={len(result.starts)} {shown}")


if __name__ == "__main__":
    main()
