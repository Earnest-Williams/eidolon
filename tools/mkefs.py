#!/usr/bin/env python3
"""Create a new EidolonFS v2 raw image without modifying any existing file."""
import argparse
import os
from pathlib import Path
import struct
import uuid

BLOCK = 4096
FIRST = 29
BANK = 14
EXT_PER = 253
PER_LEAF = 21
PIN_COUNT = 4
PIN_STRIDE = BANK + 2
PIN_SPAN = PIN_COUNT * PIN_STRIDE
CRASH_BLOCKS = 16
MAX_ENTRIES = 84
WATERMARK = 32 + 4 * 80  # root header plus the four leaf index keys
FEATURE_NAMESPACE, FEATURE_RANDOM_IDS = 4, 8
NS_RANDOM128 = 2


def crc_table():
    result = []
    for x in range(256):
        for _ in range(8):
            x = (x >> 1) ^ (0x82F63B78 if x & 1 else 0)
        result.append(x)
    return result


TABLE = crc_table()


def crc(data):
    c = 0xFFFFFFFF
    for byte in data:
        c = TABLE[(c ^ byte) & 255] ^ (c >> 8)
    return c ^ 0xFFFFFFFF


def block(payload):
    assert len(payload) <= BLOCK - 4
    body = payload.ljust(BLOCK - 4, b"\0")
    return body + struct.pack("<I", crc(body))


def key(name):
    raw = name.encode("ascii")
    if (not raw.startswith(b"/") or len(raw) >= 72 or
        any(not comp or comp in (b".", b"..") for comp in raw[1:].split(b"/")) or
        any(not 33 <= byte <= 126 or byte == 92 for byte in raw)):
        raise ValueError(f"invalid EidolonFS path: {name!r}")
    return raw


def plan(blocks, files, dirs, align=None, volume_id=None, pins=False, recycle_pins=False, times=None,
         crash=False, stable_ids=True):
    """times: UTC nanoseconds for a volume with timestamps (feature 16),
    used as every object's created/modified and generation 1's publication
    time; None for a volume without timestamps. crash: reserve the raw
    crash-dump area (feature 32) just below the pins. stable_ids: give the
    root and every object a random 128-bit identity (features 4 and 8), the
    default for volumes made with the command; False writes the original
    positional IDs. Creating an object on a stable-identity volume needs a
    trusted entropy source, which only the native kernel binds."""
    if recycle_pins:
        pins = True
    if volume_id is None:
        volume_id = uuid.uuid4().bytes
    if len(volume_id) != 16 or not any(volume_id):
        raise ValueError("expected nonzero volume UUID")
    align = {} if align is None else align
    if set(align) - set(files) or any(n not in (512, 262144) for n in align.values()):
        raise ValueError("alignment requires an existing --file and 2M or 1G")
    dirs = set(dirs)
    names = set(files) | dirs
    for name in names:
        key(name)
        parent = name.rsplit("/", 1)[0]
        while parent:
            dirs.add(parent)
            parent = parent.rsplit("/", 1)[0]
    names |= dirs
    if set(files) & dirs or len(names) > MAX_ENTRIES or not FIRST + 1 < blocks < (1 << 50):
        raise ValueError("file/directory collision, invalid volume size, or too many names")
    end = blocks - 1 - (PIN_SPAN if pins else 0) - (CRASH_BLOCKS if crash else 0)
    if end <= FIRST+1:
        raise ValueError("volume too small for pin or crash-area reservation")
    cursor, entries, extents = FIRST, [], []
    for name in sorted(names, key=lambda name: (name in align, align.get(name, 0), name)):
        size = files.get(name, 0)
        count = (size + BLOCK - 1) // BLOCK
        if count and name in align:
            cursor = (cursor + align[name] - 1) // align[name] * align[name]
        if count >= 1 << 32 or cursor + count > end:
            raise ValueError(f"{name}: volume full or file exceeds format limit")
        kind = 2 if name in dirs else 1
        entries.append((key(name), size, kind, count, cursor))
        if count:
            extents.append((name, cursor, count, size))
            cursor += count
    entries.sort()
    # Positional IDs: an object's ID is 2 + its row; the root is 1.
    ids = {name: 2 + i for i, (name, *_rest) in enumerate(entries)}
    oids = set()

    def fresh_oid():
        while True:
            oid = os.urandom(16)
            if any(oid) and oid not in oids:
                oids.add(oid)
                return oid

    root_oid = fresh_oid() if stable_ids else None
    runs, items = [], []
    for name, size, kind, count, cursor in entries:
        row = struct.pack("<72sQIII", name, size, kind, bool(count), len(runs))
        if stable_ids:
            parent_name = name.rsplit(b"/", 1)[0]
            parent = ids[parent_name] if parent_name else 1
            row += struct.pack("<QQ", ids[name], parent) + fresh_oid()
        row = row.ljust(124, b"\0")
        if times is not None:
            row += struct.pack("<QQ", times, times)
        items.append(row.ljust(192, b"\0"))
        if count:
            runs.append(struct.pack("<IIQ", 0, count, cursor))
    leaves = [items[i:i+PER_LEAF] for i in range(0, len(items), PER_LEAF)]
    features = (int(pins) | (2 if recycle_pins else 0) | (16 if times is not None else 0)
                | (32 if crash else 0)
                | (FEATURE_NAMESPACE | FEATURE_RANDOM_IDS if stable_ids else 0))
    chunks = {0: block(struct.pack("<8sIIQQQQQQ16s", b"EIDFS002", 2, BLOCK, blocks, 1, 1,
                                   0, 0, features, volume_id))}
    root = bytearray(struct.pack("<8sQIIII", b"EFSROOT2", 1, len(leaves), len(items), len(runs),
                                 (0x100 if times is not None else 0)
                                 | (NS_RANDOM128 if stable_ids else 0))
                     + b"".join(row[0][:72] + struct.pack("<Q", i + 2)
                                for i, row in enumerate(leaves)))
    if stable_ids:
        root = root.ljust(WATERMARK, b"\0")
        root += struct.pack("<Q", 2 + len(items)) + root_oid
    if times is not None:
        root = root.ljust(384, b"\0")
        struct.pack_into("<Q", root, 376, times)
    chunks[1] = block(bytes(root))
    for i, row in enumerate(leaves):
        chunks[i+2] = block(struct.pack("<8sQIIQ", b"EFSLEAF2", 1, i, len(row), 0) + b"".join(row))
    for i in range(0, len(runs), EXT_PER):
        row = runs[i:i+EXT_PER]
        chunks[6+i//EXT_PER] = block(struct.pack("<8sQIIQ", b"EFSEXT02", 1, i//EXT_PER, len(row), 0)
                                    + b"".join(row))
    return chunks, extents


def build_image(blocks, files, dirs=(), *, pins=False, recycle_pins=False, times=None, crash=False,
                stable_ids=False):
    """In-memory image for checks. Positional IDs by default: creating an
    object on a stable-identity volume needs a trusted entropy source, which
    only the native kernel binds. Pass stable_ids=True for native images."""
    chunks, extents = plan(blocks, {name: len(data) for name, data in files.items()}, dirs,
                           volume_id=bytes(range(16)), pins=pins, recycle_pins=recycle_pins,
                           times=times, crash=crash, stable_ids=stable_ids)
    image = bytearray(blocks * BLOCK)
    for i, data in chunks.items():
        image[i * BLOCK:(i + 1) * BLOCK] = data
    for name, i, _, size in extents:
        image[i * BLOCK:i * BLOCK + size] = files[name]
    return bytes(image)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("image", type=Path)
    ap.add_argument("--pins", action="store_true", help="reserve four write-once pin slots (requires M36 reader)")
    ap.add_argument("--recycle-pins", action="store_true", help="reserve four recyclable slots (requires M37 reader)")
    ap.add_argument("--crash-area", action="store_true", help="reserve a 64 KiB raw crash-dump area (requires an M101 reader)")
    ap.add_argument("--uuid", type=uuid.UUID, help="volume identity (default: generate a UUID)")
    ap.add_argument("--blocks", type=int, default=4096)
    ap.add_argument("--file", action="append", default=[], metavar="/PATH=SOURCE")
    ap.add_argument("--dir", action="append", default=[], metavar="/PATH")
    ap.add_argument("--align", action="append", default=[], metavar="/PATH={2M,1G}")
    ap.add_argument("--positional-ids", action="store_true",
                    help="write the original positional object IDs instead of stable random "
                         "identities (for images without an entropy source, which cannot create "
                         "objects on a stable-identity volume)")
    args = ap.parse_args()
    sources = {}
    for pair in args.file:
        dest, eq, source = pair.partition("=")
        if not eq or dest in sources:
            ap.error("expected unique --file /PATH=SOURCE")
        p = Path(source)
        if not p.is_file():
            ap.error(f"not a regular file: {p}")
        sources[dest] = p
    align = {}
    for spec in args.align:
        name, _, unit = spec.partition("=")
        if unit not in ("2M", "1G") or name in align:
            ap.error("expected unique --align /PATH=2M or /PATH=1G")
        align[name] = {"2M": 512, "1G": 262144}[unit]
    try:
        chunks, extents = plan(args.blocks, {k: p.stat().st_size for k, p in sources.items()}, args.dir, align, args.uuid.bytes if args.uuid else None, pins=args.pins, recycle_pins=args.recycle_pins, crash=args.crash_area, stable_ids=not args.positional_ids)
        with args.image.open("xb") as image:
            image.truncate(args.blocks * BLOCK)
            for i, data in chunks.items():
                if i:
                    image.seek(i * BLOCK)
                    image.write(data)
            for name, i, _, size in extents:
                image.seek(i * BLOCK)
                remaining = size
                with sources[name].open("rb") as fh:
                    while remaining:
                        data = fh.read(min(remaining, 1024 * 1024))
                        if not data:
                            raise ValueError(f"source shrank: {name}")
                        remaining -= len(data)
                        image.write(data)
                    if fh.read(1):
                        raise ValueError(f"source grew: {name}")
            image.flush()
            os.fsync(image.fileno())
            image.seek(0)
            image.write(chunks[0])
            image.flush()
            os.fsync(image.fileno())
    except (OSError, ValueError) as exc:
        ap.error(str(exc))


if __name__ == "__main__":
    main()
