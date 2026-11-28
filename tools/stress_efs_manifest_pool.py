#!/usr/bin/env python3
"""Deterministic stateful correctness campaign for the M70 host prototype."""
import argparse
from concurrent.futures import ProcessPoolExecutor
from contextlib import closing
from io import BytesIO
import hashlib
from pathlib import Path
import random
import sqlite3
import struct
import subprocess
import sys
import tempfile

from efs_manifest_pool import connect, import_file, restore_file

KiB = 1024
PROFILE = b"eidolon-file-manifest-v1/gear-study-1/16-64-256KiB/sha256"
GEAR = [int.from_bytes(hashlib.sha256(b"eidolon-gear-study-1:" + bytes([i])).digest()[:8], "little")
        for i in range(256)]


def expected(data):
    # Batch oracle: scan from each object start, independent of the streaming reader.
    refs, objects, offset = [], {}, 0
    while offset < len(data):
        finish = min(offset + 256 * KiB, len(data))
        word = 0
        for pos in range(offset, finish):
            word = (word * 2 + GEAR[data[pos]]) & 65535
            if pos - offset + 1 >= 16 * KiB and word == 0:
                finish = pos + 1
                break
        chunk = data[offset:finish]
        key = hashlib.sha256(chunk).digest()
        refs.append(struct.pack("<I", len(chunk)) + key)
        objects[key] = len(chunk)
        offset = finish
    filehash = hashlib.sha256(data).digest()
    raw = struct.pack("<QI", len(data), len(refs)) + filehash + b"".join(refs)
    return hashlib.sha256(PROFILE + b"\0" + raw).digest(), raw, objects


class Fragmented(BytesIO):
    def __init__(self, data, rng, fail=None):
        super().__init__(data)
        self.rng, self.fail, self.calls = rng, fail, 0

    def read(self, size):
        self.calls += 1
        if self.calls == self.fail:
            raise OSError("simulated source read failure")
        return super().read(min(size, self.rng.choice((1, 511, 4096, 16384, 33333, 65536))))


def data_for(rng, i, previous):
    mode = i % 8
    if mode == 0:
        size = rng.choice((16383, 16384, 16385, 65535, 65536, 65537, 262143, 262144, 262145, 512 * KiB))
        return rng.randbytes(size)
    if mode == 1:
        return previous
    at = rng.randrange(len(previous) + 1)
    patch = rng.randbytes(rng.randrange(1, 4097))
    if mode == 2:
        return previous[:at] + patch + previous[at:]
    if mode == 3:
        return previous[:at] + previous[at + len(patch):]
    if mode == 4:
        return previous[:at] + patch + previous[at + len(patch):]
    if mode == 5:
        return previous[:at]
    if mode == 6:
        return rng.choice((b"\0", b"test\0", b"xy")) * rng.randrange(8192)
    return (previous * 2)[:512 * KiB]


def amount(db):
    return tuple(db.execute("SELECT COUNT(*) FROM " + table).fetchone()[0]
                 for table in ("object", "manifest"))


def campaign(path, seed, cases):
    rng = random.Random(seed)
    history, known, attempted, processed = {}, set(), 0, 0
    prev = b""
    for start in range(0, cases, 32):
        with closing(connect(path)) as db:
            for i in range(start, min(start + 32, cases)):
                prev = data_for(rng, i, prev)
                key, raw, objects = expected(prev)
                initial = amount(db)
                new_bytes = sum(length for k, length in objects.items() if k not in known)
                if i % 17 == 0:
                    interrupted = Fragmented(rng.randbytes(640 * KiB), rng, fail=9)
                    try:
                        import_file(db, interrupted)
                    except OSError:
                        assert amount(db) == initial and not db.in_transaction
                    else:
                        raise AssertionError("interrupted import succeeded")
                    attempted += 1
                row = import_file(db, Fragmented(prev, rng))
                assert row["manifest"] == key.hex()
                assert row["new_object_bytes"] == new_bytes
                assert row["new_object_bytes"] + row["reused_object_bytes"] == len(prev)
                assert db.execute("SELECT data FROM manifest WHERE id=?", (key,)).fetchone() == (raw,)
                known.update(objects)
                history[key.hex()] = prev
                out = BytesIO()
                restore_file(db, key.hex(), out)
                assert out.getvalue() == prev
                processed += len(prev)
            assert amount(db) == (len(known), len(history))
    with closing(connect(path)) as db:
        for key, data in history.items():
            out = BytesIO()
            restore_file(db, key, out)
            assert out.getvalue() == data
        assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)
    return len(history), attempted, processed


def process_loss(path):
    # A subprocess stops after it has staged objects in an open import.
    # Inspect the database from a fresh connection before the next import.
    with closing(connect(path)) as db:
        before = import_file(db, BytesIO(b"previous version"))
        baseline = amount(db)
    child = r"""
import hashlib, os, sys
from efs_manifest_pool import connect, import_file
db = connect(sys.argv[1])
class Source:
    i = 0
    def read(self, n):
        self.i += 1
        if self.i == 9:
            assert db.in_transaction
            assert db.execute('SELECT count(*) FROM object').fetchone()[0] > 1
            os._exit(27)
        return hashlib.shake_256(str(self.i).encode()).digest(n)
import_file(db, Source())
"""
    p = subprocess.run([sys.executable, "-c", child, str(path)], cwd=Path(__file__).parent,
                       check=False, capture_output=True, timeout=15)
    assert p.returncode == 27, p.stderr
    with closing(connect(path)) as db:
        assert amount(db) == baseline
        out = BytesIO()
        restore_file(db, before["manifest"], out)
        assert out.getvalue() == b"previous version"
        import_file(db, BytesIO(b"next version"))
        assert amount(db) == (2, 2)
        assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)



def short_output():
    class ShortOutput(BytesIO):
        def write(self, data):
            return super().write(data[:len(data) // 2])

    with closing(connect(":memory:")) as db:
        row = import_file(db, BytesIO(b"ordinary content"))
        try:
            restore_file(db, row["manifest"], ShortOutput())
        except OSError as err:
            assert "short write" in str(err) and not db.in_transaction
        else:
            raise AssertionError("claimed a complete restore after short write")
        out = BytesIO()
        restore_file(db, row["manifest"], out)
        assert out.getvalue() == b"ordinary content"
    print("Short destination write fails instead of reporting completion; immediate full retry PASS")


def run_seed(job):
    path, seed, cases = job
    try:
        return campaign(path, seed, cases)
    except Exception as exc:
        raise RuntimeError(f"campaign failed on seed {seed}") from exc
    finally:
        path.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seeds", type=int, default=16)
    parser.add_argument("--cases", type=int, default=128)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if not 1 <= args.seeds <= 64 or not 1 <= args.cases <= 512 or not 1 <= args.jobs <= 8:
        parser.error("expected 1–64 seeds, 1–512 cases per seed and 1–8 parallel jobs")
    with tempfile.TemporaryDirectory(prefix="eidolon-m71-") as d:
        versions = faults = count = 0
        with ProcessPoolExecutor(max_workers=args.jobs) as pool:
            jobs = [(Path(d) / f"seed-{seed}.sqlite", seed, args.cases) for seed in range(args.seeds)]
            for seed, (v, f, n) in enumerate(pool.map(run_seed, jobs)):
                versions += v
                faults += f
                count += n
                print(f"Seed {seed:02d}: {args.cases} cases, {v} reopened versions, {f} interrupted imports PASS", flush=True)
        for i in range(16):
            process_loss(Path(d) / f"stop-{i}.sqlite")
        short_output()
        print(f"Total: {args.seeds * args.cases} generated file versions, {count:,} logical bytes, "
              f"{versions} verified reopen restores, {faults} read interruptions, 16 abrupt exits PASS")


if __name__ == "__main__":
    main()
