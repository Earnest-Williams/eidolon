"""Generate 8 KiB of little-endian SRAM preload words from the RV32I ELF."""
from pathlib import Path
from struct import unpack_from
import sys

SRAM_BYTES = 8192
ORACLE = bytes.fromhex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")


def payload(elf):
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected little-endian ELF32")
    kind, machine, version, entry, offset = unpack_from("<HHIII", elf, 16)
    flags = unpack_from("<I", elf, 36)[0]
    entsize, count = unpack_from("<HH", elf, 42)
    if (kind, machine, version, entry, flags, entsize) != (2, 243, 1, 0, 0, 32):
        raise ValueError("expected an executable RV32I ELF linked at reset PC zero")
    if offset + count * entsize > len(elf):
        raise ValueError("incomplete program header")
    headers = [unpack_from("<8I", elf, offset + i * entsize) for i in range(count)]
    load = [entry for entry in headers if entry[0] == 1]
    if len(load) != 1:
        raise ValueError("expected exactly one SRAM load segment")
    _, pos, vaddr, paddr, fsize, msize, perms, _ = load[0]
    if (vaddr, paddr, perms) != (0, 0, 7) or not (
        0 < fsize < msize <= SRAM_BYTES - 2048
        and fsize % 4 == 0 and pos + fsize <= len(elf)
    ):
        raise ValueError("SRAM image exceeds budget or lacks BSS")
    return elf[pos:pos + fsize], msize - fsize


def words(data):
    # Nonzero poison in BSS and stack makes clear-on-boot observable.
    data = data.ljust(SRAM_BYTES, b"\xa5")
    return "".join(f"{int.from_bytes(data[i:i+4], 'little'):08x}\n"
                   for i in range(0, len(data), 4))


if __name__ == "__main__":
    elf, normal, damaged = map(Path, sys.argv[1:])
    data, bss = payload(elf.read_bytes())
    if data.count(ORACLE) != 1:
        raise ValueError("negative fixture requires one SHA-256 oracle")
    normal.write_text(words(data), encoding="ascii")
    damaged.write_text(words(data.replace(ORACLE, bytes([ORACLE[0] ^ 1]) + ORACLE[1:])),
                       encoding="ascii")
    print(f"SERV SRAM: {len(data)} initialized bytes, {bss} zeroed by firmware, 8192 total")
