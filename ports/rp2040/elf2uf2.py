"""Package a single linked RP2040 SRAM segment, refusing flash destinations."""
from pathlib import Path
from struct import pack, unpack_from
import sys

BASE, TOP, PAGE = 0x20000000, 0x20042000, 256


def encode(elf):
    if elf[:7] != b"\x7fELF\x01\x01\x01" or len(elf) < 52:
        raise ValueError("expected little-endian ELF32")
    kind, machine, version, entry, phoff = unpack_from("<HHIII", elf, 16)
    phsize, phcount = unpack_from("<HH", elf, 42)
    if (kind, machine, version, entry, phsize, phcount) != (2, 40, 1, BASE | 1, 32, 1):
        raise ValueError("expected ARM executable with one segment and Thumb entry at SRAM base")
    typ, off, vaddr, paddr, filesz, memsz, flags, _ = unpack_from("<8I", elf, phoff)
    padded = (filesz + PAGE - 1) & -PAGE
    if (typ, vaddr, paddr, flags) != (1, BASE, BASE, 7) or not (
        0 < filesz <= memsz <= TOP - BASE - 8192
        and padded <= memsz and off + filesz <= len(elf)
    ):
        raise ValueError("load segment out of SRAM or no reserved stack")
    payload = elf[off:off + filesz].ljust(padded, b"\0")
    count = padded // PAGE
    result = bytearray()
    for i in range(count):
        data = payload[i * PAGE:(i + 1) * PAGE]
        result += (
            pack("<8I", 0x0A324655, 0x9E5D5157, 0x2000, BASE + i * PAGE,
                 PAGE, i, count, 0xE48BFF56)
            + data.ljust(476, b"\0") + pack("<I", 0x0AB16F30)
        )
    return result


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(encode(Path(sys.argv[1]).read_bytes()))
