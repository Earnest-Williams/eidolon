"""Extract a self-contained VAX .text into a 16-sector RP06 boot pack prefix."""
from pathlib import Path
from struct import unpack_from
import sys

SECTOR = 512
PAGES = 16
COOKIE_OFFSET = 0x1e00
COOKIE = b"EIDO"


def validate_disk(raw):
    if len(raw) != PAGES * SECTOR:
        raise ValueError("expected sixteen-sector disk prefix")
    if raw[2:8] != b"\xcf\x01\0\0\0\0":
        raise ValueError("missing DEC boot identification offset or wrong LBN")
    if raw[0x19e:0x1a6] != b"\x18\0\0\xe7\0\0\0\0":
        raise ValueError("invalid DEC boot identification")
    pages, load, entry, check = unpack_from("<4I", raw, 0x1a6)
    if (pages, load, entry, check) != (PAGES, 0, SECTOR, PAGES + SECTOR):
        raise ValueError("invalid block count, offset, entry, or DEC checksum")
    if not raw[SECTOR:COOKIE_OFFSET].strip(b"\0") or raw[COOKIE_OFFSET:COOKIE_OFFSET + 4] != COOKIE:
        raise ValueError("missing second stage or last-sector cookie")


def build(elf):
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected 32-bit little-endian ELF")
    if unpack_from("<HHI", elf, 16) != (1, 75, 1):
        raise ValueError("expected VAX relocatable object")
    shoff = unpack_from("<I", elf, 32)[0]
    shsize, shcount, shnames = unpack_from("<HHH", elf, 46)
    if shsize != 40 or not (0 < shnames < shcount and shoff + shsize * shcount <= len(elf)):
        raise ValueError("invalid ELF section table")
    sections = [unpack_from("<10I", elf, shoff + 40 * i) for i in range(shcount)]
    _, typ, _, _, off, size, *_ = sections[shnames]
    if typ != 3 or off + size > len(elf):
        raise ValueError("invalid ELF section name table")
    names = elf[off:off + size]
    text = None
    for name, typ, flags, addr, off, size, *_ in sections:
        if typ in (4, 9) and size:
            raise ValueError("raw bootstrap must not have unresolved relocations")
        if not (flags & 2) or not size:
            continue
        if (text is not None or names[name:name + 6] != b".text\0"
                or (typ, addr, flags) != (1, 0, 6) or off + size > len(elf)):
            raise ValueError("unexpected loadable section")
        text = elf[off:off + size]
    if text is None or not COOKIE_OFFSET + 4 <= len(text) <= PAGES * SECTOR:
        raise ValueError("VAX seed .text does not fit its disk area")
    raw = text.ljust(PAGES * SECTOR, b"\0")
    validate_disk(raw)
    return raw


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(build(Path(sys.argv[1]).read_bytes()))
