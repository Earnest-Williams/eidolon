#!/usr/bin/env python3
"""Check the independent inspector against the C timestamp fixture image.

The fixture is a random-ID volume with timestamps: /d, then /d/x written at
t=10, renamed to /d/y at t=20 and linked as /d/z at t=30 (generation 4).
"""

from __future__ import annotations

import struct
import sys
from collections.abc import Callable
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any, BinaryIO, cast

import inspect_efs
import mkefs

evaluate = cast(Callable[[BinaryIO], dict[str, Any]], inspect_efs.evaluate)
crc = cast(Callable[[bytes], int], mkefs.crc)
BLOCK: int = 4096
TIMES: int = 16
R_PUBLISHED: int = 56
R_COUNTS: int = 128
R_PTRS: int = 144
OBJECT_RECORD: int = 64


def reseal(image: bytearray, block: int) -> None:
    at: int = block * BLOCK
    body: bytes = bytes(image[at : at + 4092])
    image[at + 4092 : at + 4096] = struct.pack("<I", crc(body))


def checksum(image: bytearray, block: int) -> int:
    return cast(int, struct.unpack_from("<I", image, block * BLOCK + 4092)[0])


def spare(image: bytearray, taken: set[int]) -> int:
    """A zero block that nothing names, for a private copy."""
    for block in range(len(image) // BLOCK - 2, 3, -1):
        if block not in taken and not any(image[block * BLOCK : (block + 1) * BLOCK]):
            taken.add(block)
            return block
    raise AssertionError("no spare block")


def edit_objects(image: bytearray, root: int, change: Callable[[bytearray, int], None]) -> None:
    """Copy the objects tree of one root to private blocks, apply change to
    every object record, and repair the checksums up to the root."""
    taken: set[int] = set()
    at: int = root * BLOCK
    counts = struct.unpack_from("<III", image, at + R_COUNTS)
    for i in range(counts[1]):
        slot: int = at + R_PTRS + 16 * (counts[0] + i)
        old_index: int = struct.unpack_from("<Q", image, slot)[0]
        index: int = spare(image, taken)
        image[index * BLOCK : (index + 1) * BLOCK] = image[old_index * BLOCK : (old_index + 1) * BLOCK]
        kids: int = struct.unpack_from("<I", image, index * BLOCK + 16)[0]
        for k in range(kids):
            child: int = index * BLOCK + 32 + 16 * k
            old_leaf: int = struct.unpack_from("<Q", image, child)[0]
            leaf: int = spare(image, taken)
            image[leaf * BLOCK : (leaf + 1) * BLOCK] = image[old_leaf * BLOCK : (old_leaf + 1) * BLOCK]
            count: int = struct.unpack_from("<I", image, leaf * BLOCK + 16)[0]
            for r in range(count):
                change(image, leaf * BLOCK + 32 + OBJECT_RECORD * r)
            reseal(image, leaf)
            struct.pack_into("<QI", image, child, leaf, checksum(image, leaf))
        reseal(image, index)
        struct.pack_into("<QI", image, slot, index, checksum(image, index))
    reseal(image, root)


def report_for(image: bytes, root: Path, name: str) -> dict[str, Any]:
    path: Path = root / name
    path.write_bytes(image)
    with path.open("rb") as f:
        return evaluate(f)


def bank(report: dict[str, Any], generation: int) -> dict[str, Any]:
    found: list[dict[str, Any]] = [
        b for b in report["banks"] if b["valid"] and b["generation"] == generation
    ]
    assert len(found) == 1, report["banks"]
    return found[0]


def main() -> None:
    original: bytes = Path(sys.argv[1]).read_bytes()
    blocks: int = len(original) // BLOCK
    with TemporaryDirectory(prefix="eidolon-times-") as tmp:
        root: Path = Path(tmp)
        report: dict[str, Any] = report_for(original, root, "good.raw")
        assert report["selected"] == 4, report["selection_reason"]
        newest: dict[str, Any] = bank(report, 4)
        previous: dict[str, Any] = bank(report, 3)
        assert newest["timestamps"] and newest["timestamps_feature"]
        assert newest["published_ns"] == 30 and previous["published_ns"] == 20
        files: dict[str, Any] = newest["files"]
        for name in ("/d/y", "/d/z"):
            assert (files[name]["created_ns"], files[name]["modified_ns"]) == (10, 10)
        assert files["/d/y"]["object_id"] == files["/d/z"]["object_id"]
        assert files["/d"]["created_ns"] == 10

        # Generation 4 lives in slot 1: superblock at the end, root at 2.
        root_block: int = 2
        assert struct.unpack_from("<Q", original, root_block * BLOCK + 8)[0] == 4

        # An object record's reserved tail stays zero.
        tail: bytearray = bytearray(original)
        def mark(image: bytearray, record: int) -> None:
            image[record + OBJECT_RECORD - 1] = 1
        edit_objects(tail, root_block, mark)
        damaged: dict[str, Any] = report_for(bytes(tail), root, "tail.raw")
        assert damaged["selected"] == 3, damaged["selection_reason"]

        # Dropping the feature from the newer bank while the older keeps
        # it is a downgrade: both the C reader and the inspector refuse.
        super_at: int = (blocks - 1) * BLOCK
        lost: bytearray = bytearray(original)
        features: int = struct.unpack_from("<Q", lost, super_at + 56)[0]
        struct.pack_into("<Q", lost, super_at + 56, features & ~TIMES)
        reseal(lost, blocks - 1)
        root_at: int = root_block * BLOCK
        word: int = struct.unpack_from("<I", lost, root_at + 28)[0]
        struct.pack_into("<I", lost, root_at + 28, word & 0xFF)
        lost[root_at + R_PUBLISHED : root_at + R_PUBLISHED + 8] = bytes(8)
        def untimed(image: bytearray, record: int) -> None:
            image[record + 40 : record + 56] = bytes(16)
        edit_objects(lost, root_block, untimed)
        assert bank(report_for(bytes(lost), root, "lost-bank.raw"), 4)["valid"]
        downgraded: dict[str, Any] = report_for(bytes(lost), root, "lost.raw")
        assert downgraded["selected"] is None, downgraded["selection_reason"]

        # A feature bit the inspector does not know stays unsupported.
        unknown: bytearray = bytearray(original)
        struct.pack_into("<Q", unknown, super_at + 56, features | 128)
        reseal(unknown, blocks - 1)
        refused: dict[str, Any] = report_for(bytes(unknown), root, "unknown.raw")
        assert any(b.get("unsupported") for b in refused["banks"])
    print(
        "EFS timestamp inspector: decodes created/modified/published, "
        "rejects nonzero reserved object bytes, downgrades and unknown features PASS"
    )


if __name__ == "__main__":
    main()
