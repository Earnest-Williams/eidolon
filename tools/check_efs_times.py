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
BANK: int = 14
TIMES: int = 16


def reseal(image: bytearray, block: int) -> None:
    at: int = block * BLOCK
    body: bytes = bytes(image[at : at + 4092])
    image[at + 4092 : at + 4096] = struct.pack("<I", crc(body))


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

        # Generation 4 lives in bank 1: superblock at the end, root at 1+BANK.
        leaf: int = 2 + BANK
        row: int = leaf * BLOCK + 32 + 2 * 192
        assert original[row : row + 4] == b"/d/z"

        alias: bytearray = bytearray(original)
        alias[row + 124] = 1
        reseal(alias, leaf)
        damaged: dict[str, Any] = report_for(bytes(alias), root, "alias.raw")
        assert damaged["selected"] == 3, damaged["selection_reason"]

        # Dropping the feature from the newer bank while the older keeps
        # it is a downgrade: both the C reader and the inspector refuse.
        super_at: int = (blocks - 1) * BLOCK
        lost: bytearray = bytearray(original)
        features: int = struct.unpack_from("<Q", lost, super_at + 56)[0]
        struct.pack_into("<Q", lost, super_at + 56, features & ~TIMES)
        reseal(lost, blocks - 1)
        root_at: int = (1 + BANK) * BLOCK
        word: int = struct.unpack_from("<I", lost, root_at + 28)[0]
        struct.pack_into("<I", lost, root_at + 28, word & 0xFF)
        lost[root_at + 376 : root_at + 384] = bytes(8)
        reseal(lost, 1 + BANK)
        for index in range(3):  # /d, /d/y, /d/z
            at: int = leaf * BLOCK + 32 + index * 192
            lost[at + 124 : at + 140] = bytes(16)
        reseal(lost, leaf)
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
        "rejects timed alias rows, downgrades and unknown features PASS"
    )


if __name__ == "__main__":
    main()
