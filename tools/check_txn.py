#!/usr/bin/env python3
"""Two-generation transaction test on disposable VirtIO images, kept across reboots."""
import argparse
import os
from pathlib import Path
import re
import struct
import tempfile

from check_block import fixture, run, verify_bytes, SECTOR
from check_boot import firmware

TAG = b"EIDOLON_M4_TXN_V1"
DATA = 16
ROOT = 24
MAGIC = b"EIDM4R01"
RECOVERED = re.compile(rb"^EIDOLON_TXN_RECOVERED generation=([0-9a-f]{8}) payload-crc=([0-9a-f]{8})\r?$", re.M)


def crc32c(buf):
    c = 0xffffffff
    for byte in buf:
        c ^= byte
        for _ in range(8):
            c = (c >> 1) ^ (0x82f63b78 if c & 1 else 0)
    return c ^ 0xffffffff


def sector_range(sector):
    return slice(sector * SECTOR, (sector + 1) * SECTOR)


def expected_generation(gen):
    data = bytearray((gen * 37 + i * 19) & 255 for i in range(SECTOR))
    struct.pack_into("<I", data, 0, gen)
    slot = (gen - 1) & 1
    root = bytearray(SECTOR)
    struct.pack_into("<8sIII", root, 0, MAGIC, gen, DATA + slot, crc32c(data))
    struct.pack_into("<I", root, 508, crc32c(root[:508]))
    return (DATA + slot, data), (ROOT + slot, root)


def replace(image, *changes):
    result = bytearray(image)
    for sector, buf in changes:
        result[sector_range(sector)] = buf
    return bytes(result)


def marker(gen, stage):
    return f"EIDOLON_TXN_STAGE generation={gen:08x} stage={stage}".encode()


def require(predicate, desc):
    if not predicate:
        raise RuntimeError(desc)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--timeout", type=float, default=25)
    args = p.parse_args()
    try:
        code, variables = firmware()
        with tempfile.TemporaryDirectory(prefix="eidolon-m4-fixtures-") as d:
            temp = Path(d)

            def image(name, buf):
                path = temp / f"{name}.raw"
                path.write_bytes(buf)
                return path

            def publish(path, gen, n, expect_error=None, inject_config=None):
                serial = run(args, code, variables, f"txn-publish-{gen}-{path.stem}", "txn", path, False,
                             "txn-publish", n, expect_failure=expect_error, inject_config=inject_config)
                ms = marker(gen, "acknowledged") if gen else b"EIDOLON_TXN_STAGE"
                require((ms in serial) == bool(gen), f"{path.name}: wrong commit acknowledgment")

            def recover(path, allowed, n):
                before = path.read_bytes()
                serial = run(args, code, variables, f"txn-recover-{path.stem}", "txn-recover", path, True,
                             "txn-recover", n)
                matches = RECOVERED.findall(serial)
                require(len(matches) == 1, "expected exactly one recovery record")
                gen, digest = (int(x, 16) for x in matches[0])
                require(gen in allowed, f"{path.stem}: recovered generation {gen}; expected {allowed}")
                wanted = crc32c(expected_generation(gen)[0][1]) if gen else 0
                require(digest == wanted, f"{path.stem}: recovered generation/payload mismatch")
                verify_bytes(path, before)
                print(f"txn-recover-{path.stem}: generation={gen}, payload CRC32C={digest:08x}")
                return gen

            blank = bytearray(fixture())
            blank[sector_range(0)] = TAG.ljust(SECTOR, b"\0")
            for idx, seed in ((15, 29), (18, 123), (23, 17), (26, 193)):
                blank[sector_range(idx)] = bytes((seed + i * 7) & 255 for i in range(SECTOR))
            blank = bytes(blank)
            recover(image("empty", blank), (0,), 3)

            first = image("first", blank)
            publish(first, 1, 8)
            baseline = replace(blank, *expected_generation(1))
            verify_bytes(first, baseline)
            recover(first, (1,), 4)

            second = image("second", baseline)
            publish(second, 2, 9)
            new = replace(baseline, *expected_generation(2))
            verify_bytes(second, new)
            recover(second, (2,), 5)

            third = image("third", new)
            publish(third, 3, 10)
            verify_bytes(third, replace(new, *expected_generation(3)))
            recover(third, (3,), 5)

            for cut, stage in enumerate(("data-written", "data-flushed", "root-written"), start=1):
                prior = replace(baseline, (1, bytes([cut]).ljust(SECTOR, b"\0")))
                payload_only = replace(prior, expected_generation(2)[0])
                complete = replace(prior, *expected_generation(2))
                path = image(stage, prior)
                run(args, code, variables, f"txn-cut-{stage}", "txn", path, False,
                    "", 0, interrupt_at=marker(2, stage) + b"\r\n")
                observed = path.read_bytes()
                possibilities = ((prior, payload_only), (payload_only,), (payload_only, complete))[cut - 1]
                require(observed in possibilities, f"{stage}: mixed or out-of-scope disk bytes")
                # Do not restore or change this disk between the interruption and recovery.
                wanted = 2 if observed == complete else 1
                recover(path, (wanted,), 5 if wanted == 2 else 4)

            for name, sector, byte, reads in (("torn-root", ROOT + 1, 272, 4),
                                              ("bad-payload", DATA + 1, 29, 5)):
                # Independent corruption fixture; not presented as observed crash behavior.
                part = bytearray(new[sector_range(sector)])
                part[byte] ^= 0x01
                path = image(name, replace(new, (sector, part)))
                recover(path, (1,), reads)

            bad = image("both-roots-invalid", replace(new, (ROOT, bytes([0xcc]) * SECTOR),
                                                         (ROOT + 1, bytes([0xdd]) * SECTOR)))
            before = bad.read_bytes()
            publish(bad, 0, 0, "txn-no-valid-generation")
            verify_bytes(bad, before)

            for phase in ("data", "root"):
                config = temp / f"{phase}-flush-error.conf"
                transition = ('[set-state]\nevent = "flush_to_disk"\nstate = "1"\nnew_state = "2"\n\n'
                              if phase == "root" else "")
                config.write_text(transition + '[inject-error]\nevent = "flush_to_disk"\n'
                                  f'state = "{2 if transition else 1}"\nerrno = "5"\nonce = "on"\n')
                path = image(f"{phase}-flush-error", baseline)
                publish(path, 0, 0, f"txn-{phase}-flush", config)
                payload_only = replace(baseline, expected_generation(2)[0])
                observed = path.read_bytes()
                possibilities = (baseline, payload_only) if phase == "data" else (payload_only, new)
                require(observed in possibilities, f"{phase} flush error: mixed or out-of-scope disk bytes")
                wanted = 2 if observed == new else 1
                recover(path, (wanted,), 5 if wanted == 2 else 4)

            print("txn: all persistent-image, corruption, and backend I/O error cases passed")
    except (OSError, ValueError, RuntimeError) as error:
        p.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
