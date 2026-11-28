"""Validate the delivered C3 flash artifact and exercise Espressif QEMU's ROM path."""
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time


def unpack_image(image):
    if len(image) < 80:
        raise ValueError("truncated ESP32-C3 image")
    if image[:4] != bytes((0xe9, 2, 2, 0x20)):
        raise ValueError("bad magic, segment count or SPI geometry")
    if int.from_bytes(image[4:8], "little") != 0x403b0000:
        raise ValueError("wrong entry")
    if image[12:14] != b"\x05\0" or image[23] != 1:
        raise ValueError("wrong chip identifier or no digest")

    pos = 24
    checksum = 0xef
    segments = []
    for base in (0x403b0000, 0x3fc90000):
        if pos + 8 > len(image) - 32:
            raise ValueError("segment header missing")
        start, count = struct.unpack_from("<II", image, pos)
        pos += 8
        if start != base or not 0 < count <= 65536 or count % 4 or pos + count >= len(image) - 32:
            raise ValueError("bad SRAM range")
        segments.append((start, count))
        for b in image[pos:pos + count]:
            checksum ^= b
        pos += count

    checksum_at = len(image) - 33
    if (checksum_at % 16 != 15 or not 0 <= checksum_at - pos < 16
            or any(image[pos:checksum_at]) or image[checksum_at] != checksum):
        raise ValueError("bad segment checksum or padding")
    if hashlib.sha256(image[:-32]).digest() != image[-32:]:
        raise ValueError("bad validation digest")
    return segments


def boot(qemu, image, expected):
    with tempfile.TemporaryDirectory() as d:
        flash = Path(d) / "flash.bin"
        uart = Path(d) / "uart.log"
        flash.write_bytes(image)
        command = [
            qemu, "-machine", "esp32c3", "-display", "none", "-monitor", "none", "-no-reboot",
            "-serial", f"file:{uart}", "-drive", f"file={flash},if=mtd,format=raw",
        ]
        with tempfile.TemporaryFile() as diagnostic:
            process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=diagnostic,
                                       stderr=subprocess.STDOUT)
            try:
                expires = time.monotonic() + 8
                while process.poll() is None and time.monotonic() < expires:
                    if uart.exists() and expected in uart.read_bytes()[:32768]:
                        break
                    time.sleep(0.02)
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                diagnostic.seek(0)
                detail = diagnostic.read().decode(errors="replace")
        serial = uart.read_bytes()[:32768] if uart.exists() else b""
        if expected not in serial:
            raise RuntimeError("QEMU did not reach the expected state:\n"
                               + detail + serial.decode(errors="replace"))
        if flash.read_bytes() != image:
            raise RuntimeError("the test firmware unexpectedly wrote flash")
        return serial.decode(errors="replace")


def check(qemu, bootfile, flashfile, multiply):
    if multiply not in ("M", "software"):
        raise ValueError("multiply must be M or software")
    image = Path(bootfile).read_bytes()
    flash = Path(flashfile).read_bytes()
    segments = unpack_image(image)
    if len(flash) != (4 << 20) or flash != image.ljust(4 << 20, b"\xff"):
        raise ValueError("not a 4 MiB flash image containing the supplied boot image at zero")
    for offset in (0, 32, -1):
        damaged = bytearray(image)
        damaged[offset] ^= 1
        try:
            unpack_image(damaged)
        except ValueError:
            pass
        else:
            raise AssertionError("corrupted image passed static verification")

    serial = boot(qemu, flash, b"eidolon: RV32 boot OK")
    markers = ["ESP-ROM:esp32c3", "SPI_FAST_FLASH_BOOT"]
    markers.extend(rf"load:0x{base:08x},len:0x{n:x}" for base, n in segments)
    markers += ["entry 0x403b0000", "eidolon: RV32 entry board=esp32c3",
                "eidolon: BSS and shared SHA-256 OK", f"eidolon: multiply={multiply} verified",
                "eidolon: RV32 boot OK"]
    pos = 0
    for marker in markers:
        pos = serial.index(marker, pos) + len(marker)
    if not re.search(r"eidolon: misa=0x[0-9a-f]{8} hart=0x00000000", serial):
        raise AssertionError("missing hart/ISA discovery")
    print(serial.strip())

    negative = boot(qemu, b"\0" + flash[1:], b"invalid header: 0x20020200")
    if "eidolon:" in negative:
        raise AssertionError("invalid flash header reached the firmware")
    print("ROM rejected corrupted header before Eidolon entry")


if __name__ == "__main__":
    check(*sys.argv[1:])
