"""Pack the freestanding ELF into the ESP32-C3 ROM's SPI boot image."""
from hashlib import sha256
from pathlib import Path
from struct import pack, unpack_from
import sys

IRAM = (0x403b0000, 0x403c0000)
DRAM = (0x3fc90000, 0x3fca0000)
FLASH_BYTES = 4 * 1024 * 1024


def image(elf):
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected little-endian ELF32")
    kind, machine, version, entry, phoff = unpack_from("<HHIII", elf, 16)
    phsize, phcount = unpack_from("<HH", elf, 42)
    if (kind, machine, version, entry, phsize) != (2, 243, 1, IRAM[0], 32):
        raise ValueError("expected RISC-V executable with IRAM entry and two segments")
    if phoff + phcount * phsize > len(elf):
        raise ValueError("incomplete program headers")

    headers = [unpack_from("<8I", elf, phoff + i * phsize) for i in range(phcount)]
    load = [ph for ph in headers if ph[0] == 1]
    if len(load) != 2:
        raise ValueError("expected precisely two loadable segments")
    segments = []
    for ph, ((lo, hi), flags) in zip(load, ((IRAM, 5), (DRAM, 6))):
        typ, off, vaddr, paddr, size, memsize, attr, _ = ph
        if (typ, vaddr, paddr, attr) != (1, lo, lo, flags) or not (
            0 < size <= memsize <= hi - lo
            and size % 4 == 0 and off + size <= len(elf)
        ):
            raise ValueError("invalid SRAM load segment")
        segments.append((paddr, elf[off:off + size]))

    # DIO, 4 MiB, 40 MHz; ESP32-C3 (id 5), no revision restriction,
    # and an appended integrity digest (not a secure-boot signature).
    boot = bytearray(pack("<BBBBI", 0xe9, len(segments), 2, 0x20, entry))
    boot += pack("<BBBBHBHH4xB", 0xee, 0, 0, 0, 5, 0, 0, 0xffff, 1)
    checksum = 0xef
    for address, data in segments:
        boot += pack("<II", address, len(data))
        boot += data
        for byte in data:
            checksum ^= byte
    boot += bytes((15 - len(boot)) % 16)
    boot.append(checksum)
    return bytes(boot) + sha256(boot).digest()


if __name__ == "__main__":
    action, source, dest = sys.argv[1:]
    data = Path(source).read_bytes()
    if action == "elf":
        out = image(data)
    elif action == "flash":
        if len(data) >= FLASH_BYTES or data[:1] != b"\xe9":
            raise ValueError("not a small ESP ROM boot image")
        out = data.ljust(FLASH_BYTES, b"\xff")
    else:
        raise ValueError("expected elf or flash")
    Path(dest).write_bytes(out)
