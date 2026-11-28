"""Package an AM335x GP SRAM image as a little-endian, CH-prefixed MLO."""
from pathlib import Path
from struct import pack, unpack_from
import sys

BASE, SLICE, STACK = 0x402F0400, 48 * 1024, 8192


def package(elf):
    if elf[:7] != b"\x7fELF\x01\x01\x01" or len(elf) < 52:
        raise ValueError("expected little-endian ELF32")
    kind, machine, version, entry, phoff = unpack_from("<HHIII", elf, 16)
    phsize, phcount = unpack_from("<HH", elf, 42)
    if (kind, machine, version, entry, phsize, phcount) != (2, 40, 1, BASE, 32, 1):
        raise ValueError("expected ARM executable with its entry at AM335x SRAM base")
    typ, off, virt, phys, size, used, flags, _ = unpack_from("<8I", elf, phoff)
    if (typ, virt, phys, flags) != (1, BASE, BASE, 7) or not (
        32 <= size <= used <= SLICE - STACK and off + size <= len(elf) and size % 4 == 0
    ):
        raise ValueError("invalid AM335x load segment")
    # A standard disabled CHSETTINGS item. ROM makes no changes from this item.
    ch = pack("<II12x12s", 64, 12, b"CHSETTINGS") + b"\xff" * 32
    ch += pack("<IBBHI", 0xc0c0c0c1, 0, 1, 0, 0)
    # Use the omapimage MLO byte count (GP header plus payload).
    return ch.ljust(512, b"\0") + pack("<II", size + 8, BASE) + elf[off:off + size]


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(package(Path(sys.argv[1]).read_bytes()))
