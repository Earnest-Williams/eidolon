"""Extract the ARM ROM segment and fill the standard GBA cartridge header."""
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
import sys

BASE, RAM_BASE = 0x08000000, 0x03000000
LOGO_SHA = "08a0153cfd6b0ea54b938f7d209933fa849da0d56f5a34c481060c9ff2fad818"


def cartridge(elf, logo):
    if len(logo) != 156 or sha256(logo).hexdigest() != LOGO_SHA:
        raise ValueError("unexpected cartridge logo field")
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected little-endian ELF32")
    kind, machine, version, entry, phoff = unpack_from("<HHIII", elf, 16)
    phsize, phcount = unpack_from("<HH", elf, 42)
    if (kind, machine, version, entry, phsize, phcount) != (2, 40, 1, BASE, 32, 2):
        raise ValueError("expected ARM cartridge executable with ROM and IWRAM segments")
    typ, off, virt, phys, size, used, flags, _ = unpack_from("<8I", elf, phoff)
    if (typ, virt, phys, flags) != (1, BASE, BASE, 5) or not (
        192 < size == used <= 32 * 1024 * 1024 and off + size <= len(elf)
    ):
        raise ValueError("invalid ROM segment")
    typ, _, virt, phys, data, memory, flags, _ = unpack_from("<8I", elf, phoff + 32)
    if (typ, virt, phys, data, flags) != (1, RAM_BASE, RAM_BASE, 0, 6) or not 4 <= memory <= 0x6f00:
        raise ValueError("invalid IWRAM BSS segment")
    rom = bytearray(elf[off:off + size])
    if rom[:4] != b"\x2e\x00\x00\xea" or any(rom[4:192]):
        raise ValueError("expected branch to 0xc0 and a reserved blank header")
    rom[4:160] = logo
    rom[0xa0:0xac] = b"EIDOLON".ljust(12, b"\0")
    rom[0xac:0xb0] = b"EIDL"
    rom[0xb0:0xb2] = b"00"
    rom[0xb2] = 0x96
    rom[0xbd] = (-(0x19 + sum(rom[0xa0:0xbd]))) & 255
    return rom.ljust(1 << (len(rom) - 1).bit_length(), b"\xff")


if __name__ == "__main__":
    logo = bytes.fromhex(Path(sys.argv[2]).read_text())
    Path(sys.argv[3]).write_bytes(cartridge(Path(sys.argv[1]).read_bytes(), logo))
