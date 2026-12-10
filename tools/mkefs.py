#!/usr/bin/env python3
"""Create a new EidolonFS v3 raw image without modifying any existing file."""
import argparse
import os
from pathlib import Path
import struct
import uuid

BLOCK = 4096
FIRST = 3  # superblock, then the two root header slots
PATH = 128
PIN_COUNT = 4
PIN_STRIDE = 3
PIN_SPAN = PIN_COUNT * PIN_STRIDE
CRASH_BLOCKS = 16
META_RESERVE = 32  # src/efs.h EFS_META_RESERVE
COMMIT_METADATA = 9  # src/efs.h EFS_COMMIT_METADATA
MAX_ENTRIES = 16384
MAX_EXTENTS = 32768
FEATURE_NAMESPACE, FEATURE_RANDOM_IDS = 4, 8
NS_RANDOM128 = 2
# Trees, their leaf markers, record sizes and records per leaf.
LEAF_MAGIC = (b"EFSBIND3", b"EFSOBJS3", b"EFSRUNS3")
RECORD = (PATH + 16, 64, 24)
PER_LEAF = tuple((BLOCK - 36) // size for size in RECORD)
PER_INDEX = (BLOCK - 36) // 16
INDEX_MAX = 16
R_NEXT, R_ROOT_OID, R_PUBLISHED, R_COUNTS, R_PTRS = 32, 40, 56, 128, 144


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
    if (not raw.startswith(b"/") or len(raw) >= PATH or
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
    if set(files) & dirs or len(names) > MAX_ENTRIES or not FIRST + 1 < blocks <= (1 << 22):
        raise ValueError("file/directory collision, invalid volume size, or too many names")
    end = blocks - 1 - (PIN_SPAN if pins else 0) - (CRASH_BLOCKS if crash else 0)
    if end <= FIRST+1:
        raise ValueError("volume too small for pin or crash-area reservation")
    meta_blocks = metadata_blocks(len(names), sum(1 for name in names if files.get(name, 0)))
    cursor, entries, extents = FIRST + meta_blocks, [], []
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
    # Locators follow path order; the root directory is 1.
    ids = {name: 2 + i for i, (name, *_rest) in enumerate(entries)}
    oids = set()

    def fresh_oid():
        while True:
            oid = os.urandom(16)
            if any(oid) and oid not in oids:
                oids.add(oid)
                return oid

    root_oid = fresh_oid() if stable_ids else bytes(16)
    bindings, objects, runs = [], [], []
    for name, size, kind, count, cursor in entries:
        parent_name = name.rsplit(b"/", 1)[0]
        parent = ids[parent_name] if parent_name else 1
        bindings.append(name.ljust(PATH, b"\0") + struct.pack("<QQ", ids[name], parent))
        objects.append(struct.pack("<Q16sQIIQQQ", ids[name], fresh_oid() if stable_ids else bytes(16),
                                   size, kind, int(bool(count)),
                                   times or 0, times or 0, 0))
        if count:
            runs.append(struct.pack("<QIIQ", ids[name], 0, count, cursor))
    if len(runs) > MAX_EXTENTS:
        raise ValueError("too many extents")
    features = (int(pins) | (2 if recycle_pins else 0) | (16 if times is not None else 0)
                | (32 if crash else 0)
                | (FEATURE_NAMESPACE | FEATURE_RANDOM_IDS if stable_ids else 0))
    chunks = {0: block(struct.pack("<8sIIQQQQQQ16s", b"EIDFS003", 3, BLOCK, blocks, 1, 1,
                                   0, 0, features, volume_id))}
    trees = []
    meta = iter(range(FIRST, FIRST + meta_blocks))
    for tree, records in enumerate((bindings, objects, runs)):
        leaves = []
        for group in split(records, PER_LEAF[tree]):
            at = next(meta)
            chunks[at] = block(struct.pack("<8sQII8x", LEAF_MAGIC[tree], 1, len(group), tree) + b"".join(group))
            leaves.append((at, chunks[at], len(group)))
        index = []
        for group in split(leaves, PER_INDEX):
            at = next(meta)
            chunks[at] = block(struct.pack("<8sQII8x", b"EFSINDX3", 1, len(group), tree) +
                               b"".join(pointer(*leaf) for leaf in group))
            index.append(pointer(at, chunks[at], sum(leaf[2] for leaf in group)))
        if len(index) > INDEX_MAX:
            raise ValueError("too many names for one volume")
        trees.append(index)
    root = bytearray(struct.pack("<8sQIIII", b"EFSROOT3", 1, len(bindings), len(objects), len(runs),
                                 (0x100 if times is not None else 0) | (NS_RANDOM128 if stable_ids else 0)))
    root = root.ljust(R_PTRS, b"\0")
    struct.pack_into("<Q16s", root, R_NEXT, 2 + len(entries), root_oid)
    if times is not None:
        struct.pack_into("<Q", root, R_PUBLISHED, times)
    struct.pack_into("<III", root, R_COUNTS, *(len(index) for index in trees))
    root += b"".join(b"".join(index) for index in trees)
    chunks[1] = block(bytes(root))
    return chunks, extents


def split(items, cap):
    """The fewest groups of at most cap items, filled evenly."""
    count = (len(items) + cap - 1) // cap
    groups, at = [], 0
    for i in range(count):
        size = len(items) // count + (i < len(items) % count)
        groups.append(items[at:at + size])
        at += size
    return groups


def pointer(at, data, count):
    return struct.pack("<QII", at, struct.unpack_from("<I", data, BLOCK - 4)[0], count)


def metadata_blocks(entries, extents):
    total = 0
    for count, cap in zip((entries, entries, extents), PER_LEAF):
        leaves = (count + cap - 1) // cap
        total += leaves + (leaves + PER_INDEX - 1) // PER_INDEX
    return total


def minimum_blocks(sizes, dirs=(), *, pins=False, crash=False):
    """The smallest volume plan() accepts for files of these sizes: data,
    metadata, both superblocks and any pin or crash reservation. A volume
    that the kernel will write to needs room beyond this."""
    names = set(sizes) | set(dirs)
    for name in list(names):
        parent = name.rsplit("/", 1)[0]
        while parent:
            names.add(parent)
            parent = parent.rsplit("/", 1)[0]
    data = sum((size + BLOCK - 1) // BLOCK for size in sizes.values())
    extents = sum(1 for size in sizes.values() if size)
    return (FIRST + metadata_blocks(len(names), extents) + data + 1 + (PIN_SPAN if pins else 0)
            + (CRASH_BLOCKS if crash else 0))


def spare_blocks(blocks, sizes, dirs=(), *, pins=False, crash=False):
    """Blocks a freshly made volume leaves for file data, beyond the
    metadata reserve that the kernel keeps for publishing deletions."""
    end = blocks - 1 - (PIN_SPAN if pins else 0) - (CRASH_BLOCKS if crash else 0)
    used = minimum_blocks(sizes, dirs) - 1
    return end - used - meta_reserve(end)


def meta_reserve(end):
    """Blocks the kernel keeps from file data on a volume whose data area
    ends at end (src/efs.c meta_reserve)."""
    area = end - FIRST
    return min(max(area // 8, 2 * COMMIT_METADATA), META_RESERVE, area // 2)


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
