"""Extract the linked little-endian RV64 boot Image, including RAM reservation."""
from pathlib import Path
import struct
import sys

BOARD_LOAD = 0x40200000


def verify_relocations(elf, image_size):
    # ld.lld --emit-relocs retains the symbolic reasons for address-like
    # words; allow position-relative references, not absolute pointer tables.
    shoff = struct.unpack_from("<Q", elf, 40)[0]
    entsize, count = struct.unpack_from("<HH", elf, 58)
    if entsize != 64 or not count:
        raise ValueError("missing ELF section metadata")
    saw_size = False
    for i in range(count):
        _, typ, _, _, off, size, _, _, _, entsize = struct.unpack_from(
            "<II4QII2Q", elf, shoff + 64 * i)
        if typ != 4:  # SHT_RELA
            continue
        if entsize != 24 or size % 24:
            raise ValueError("invalid relocation range")
        for at in range(off, off + size, 24):
            addr, info, _ = struct.unpack_from("<QQq", elf, at)
            reloc = info & 0xffffffff
            if reloc == 2 and addr == BOARD_LOAD + 16 and not saw_size:
                saw_size = True  # The header's absolute offset/size, never a pointer.
            elif reloc not in {16, 17, 18, 19, 23, 24, 25, 44, 45} or not (
                BOARD_LOAD + 64 <= addr < BOARD_LOAD + image_size
            ):
                raise ValueError(f"unexpected relocation type {reloc} at {addr:#x}")
    if not saw_size:
        raise ValueError("missing retained header-size relocation")


def extract(elf):
    if elf[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("requires ELF64 little-endian image")
    kind, machine, version, entry, phoff = struct.unpack_from("<HHIQQ", elf, 16)
    phsize, phcount = struct.unpack_from("<HH", elf, 54)
    if (kind, machine, version, entry, phsize) != (2, 243, 1, BOARD_LOAD, 56):
        raise ValueError("invalid RV64 entry or ELF program header")
    loads = []
    for i in range(phcount):
        sym = struct.unpack_from("<II6Q", elf, phoff + i * phsize)
        if sym[0] == 1:
            loads.append(sym)
    if len(loads) != 2:
        raise ValueError("expected one read-only payload and one zero-fill region")
    _, flags, off, v, p, n, mem_size, _ = loads[0]
    if (flags, v, p) != (5, entry, entry) or not 64 < n == mem_size <= len(elf) - off:
        raise ValueError("invalid loadable payload")
    _, flags, _, v, p, files, mem_size, _ = loads[1]
    if (flags, files) != (6, 0) or p != v or v < entry + n or mem_size < 8192:
        raise ValueError("invalid stack/BSS reservation")
    raw = elf[off:off + n]
    code0, code1, textoff, size, flags, ver, r1, r2, magic, magic2, r3 = struct.unpack_from(
        "<IIQQQIIQQII", raw)
    if (code0, code1, textoff, flags, ver, r1, r2, magic, magic2, r3) != (
        0x0400006f, 0x13, 0x200000, 0, 2, 0, 0, 0x5643534952, 0x05435352, 0
    ) or not n <= size <= 65536 or size != v + mem_size - entry:
        raise ValueError("invalid flat RISC-V boot header")
    verify_relocations(elf, size)
    return raw.ljust(size, b"\0")


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(extract(Path(sys.argv[1]).read_bytes()))
