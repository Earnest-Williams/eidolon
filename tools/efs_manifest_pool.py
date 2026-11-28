#!/usr/bin/env python3
"""Host-only immutable file-manifest pool. This is not an EidolonFS disk."""
import argparse
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import struct
import tempfile

from bench_efs_chunking import KIB, Policy

PROFILE = b"eidolon-file-manifest-v1/gear-study-1/16-64-256KiB/sha256"
POLICY = Policy("cdc", 64 * KIB)
MAX_CHUNK = 256 * KIB
MAX_REFS = 16384
READ = 64 * KIB
HEAD = struct.Struct("<QI32s")
REF = struct.Struct("<I32s")


def digest(data):
    return hashlib.sha256(data).digest()


def connect(path):
    db = sqlite3.connect(path, isolation_level=None)
    try:
        db.execute("PRAGMA synchronous=FULL")
        db.execute("BEGIN IMMEDIATE")
        db.execute("CREATE TABLE IF NOT EXISTS profile(value BLOB PRIMARY KEY)")
        db.execute("INSERT INTO profile VALUES (?) ON CONFLICT DO NOTHING", (PROFILE,))
        if db.execute("SELECT value FROM profile").fetchall() != [(PROFILE,)]:
            raise ValueError("pool profile mismatch")
        db.execute("CREATE TABLE IF NOT EXISTS object(id BLOB PRIMARY KEY, data BLOB NOT NULL)")
        db.execute("CREATE TABLE IF NOT EXISTS manifest(id BLOB PRIMARY KEY, data BLOB NOT NULL)")
        db.commit()
        return db
    except BaseException:
        db.close()
        raise


def chunks(source):
    pending = bytearray()
    start = 0

    def parts():
        while block := source.read(READ):
            pending.extend(block)
            yield block

    for end in POLICY.cuts(parts()):
        n = end - start
        chunk = bytes(pending[:n])
        del pending[:n]
        start = end
        yield chunk


def import_file(db, source):
    refs, total, added, reused = [], 0, 0, 0
    sha = hashlib.sha256()
    db.execute("BEGIN IMMEDIATE")
    try:
        for chunk in chunks(source):
            if len(refs) >= MAX_REFS:
                raise ValueError("too many file references")
            key = digest(chunk)
            old = db.execute("SELECT data FROM object WHERE id=?", (key,)).fetchone()
            if old is None:
                db.execute("INSERT INTO object VALUES (?,?)", (key, chunk))
                added += len(chunk)
            elif old[0] == chunk:
                reused += len(chunk)
            else:
                raise ValueError("existing object failed verification")
            refs.append(REF.pack(len(chunk), key))
            sha.update(chunk)
            total += len(chunk)
        raw = HEAD.pack(total, len(refs), sha.digest()) + b"".join(refs)
        key = digest(PROFILE + b"\0" + raw)
        old = db.execute("SELECT data FROM manifest WHERE id=?", (key,)).fetchone()
        if old is None:
            db.execute("INSERT INTO manifest VALUES (?,?)", (key, raw))
        elif old[0] != raw:
            raise ValueError("existing manifest failed verification")
        db.commit()
        return {"manifest": key.hex(), "file_sha256": sha.hexdigest(), "bytes": total,
                "new_object_bytes": added, "reused_object_bytes": reused, "references": len(refs)}
    except BaseException:
        db.rollback()
        raise


def restore_file(db, key, output):
    if not re.fullmatch("[0-9a-f]{64}", key):
        raise ValueError("expected a lowercase manifest SHA-256")
    binary = bytes.fromhex(key)
    db.execute("BEGIN")
    try:
        row = db.execute("SELECT data FROM manifest WHERE id=?", (binary,)).fetchone()
        if row is None:
            raise ValueError("manifest not found")
        raw = row[0]
        if not HEAD.size <= len(raw) <= HEAD.size + MAX_REFS * REF.size or digest(PROFILE + b"\0" + raw) != binary:
            raise ValueError("manifest failed verification")
        total, count, file_hash = HEAD.unpack_from(raw)
        if len(raw) != HEAD.size + count * REF.size:
            raise ValueError("manifest length mismatch")
        sha, length = hashlib.sha256(), 0
        for n, ref in REF.iter_unpack(raw[HEAD.size:]):
            if not 0 < n <= MAX_CHUNK or length + n > total:
                raise ValueError("invalid reference length")
            obj = db.execute("SELECT data FROM object WHERE id=?", (ref,)).fetchone()
            if obj is None or len(obj[0]) != n or digest(obj[0]) != ref:
                raise ValueError("missing or invalid object")
            if output.write(obj[0]) != n:
                raise OSError("short write restoring verified object")
            sha.update(obj[0])
            length += n
        if total != length or sha.digest() != file_hash:
            raise ValueError("file digest mismatch")
        db.commit()
    except BaseException:
        db.rollback()
        raise


def restore_path(db, key, destination):
    with tempfile.NamedTemporaryFile(dir=destination.parent, prefix=".efs-restore-", delete=False) as out:
        temp = Path(out.name)
        try:
            restore_file(db, key, out)
            out.flush()
            os.fsync(out.fileno())
            # No overwrite, including if a destination appeared during restore.
            os.link(temp, destination)
        finally:
            temp.unlink(missing_ok=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--pool", required=True, type=Path)
    sub = p.add_subparsers(dest="command", required=True)
    imp = sub.add_parser("import")
    imp.add_argument("source", type=Path)
    out = sub.add_parser("restore")
    out.add_argument("manifest")
    out.add_argument("destination", type=Path)
    args = p.parse_args()
    try:
        with closing(connect(args.pool)) as db:
            if args.command == "import":
                with args.source.open("rb") as source:
                    print(json.dumps(import_file(db, source), sort_keys=True))
            else:
                restore_path(db, args.manifest, args.destination)
    except (ValueError, OSError, sqlite3.Error) as exc:
        p.exit(1, f"{exc}\n")


if __name__ == "__main__":
    main()
