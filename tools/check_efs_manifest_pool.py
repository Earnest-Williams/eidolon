#!/usr/bin/env python3
"""Host integration evidence for immutable file manifests and object reuse."""
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from efs_manifest_pool import PROFILE, connect, import_file

ROOT = Path(__file__).resolve().parent.parent


def main():
    original = (ROOT / "vendor/luau-0.748.tar.gz").read_bytes()
    edited = hashlib.shake_256(b"insert").digest(211) + original
    with tempfile.TemporaryDirectory(prefix="eidolon-manifest-") as tmp:
        root = Path(tmp)
        pool = root / "prototype.sqlite"
        cmd = [sys.executable, str(ROOT / "tools/efs_manifest_pool.py"), "--pool", str(pool)]

        def cli(*args, ok=True):
            result = subprocess.run([*cmd, *args], capture_output=True, check=False, timeout=25)
            assert (result.returncode == 0) == ok, result
            return result

        orig = root / "old"
        orig.write_bytes(original)
        new = root / "new"
        new.write_bytes(edited)
        first = json.loads(cli("import", orig).stdout)
        second = json.loads(cli("import", new).stdout)
        again = json.loads(cli("import", new).stdout)
        assert first["manifest"] != second["manifest"] == again["manifest"]
        assert second["reused_object_bytes"] / len(edited) > 0.98
        assert again["new_object_bytes"] == 0
        old_refs, new_refs = (manifest_refs(pool, row["manifest"]) for row in (first, second))
        assert old_refs & new_refs
        with closing(sqlite3.connect(pool)) as db:
            ids = {row[0] for row in db.execute("SELECT id FROM object")}
            assert ids == old_refs | new_refs
            assert db.execute("SELECT COUNT(*) FROM manifest").fetchone()[0] == 2
        for i, (row, want) in enumerate(((first, original), (second, edited))):
            dst = root / f"restored-{i}"
            cli("restore", row["manifest"], dst)
            assert dst.read_bytes() == want
            assert row["file_sha256"] == hashlib.sha256(want).hexdigest()
            cli("restore", row["manifest"], dst, ok=False)
            assert dst.read_bytes() == want
        print(f'Prefix insertion: {second["reused_object_bytes"]:,}/{len(edited):,} bytes reused; '
              'both versions restored byte-for-byte after reopening, no overwrite PASS')

        with closing(connect(pool)) as db:
            def counts():
                return tuple(db.execute(f"SELECT COUNT(*) FROM {name}").fetchone()[0]
                             for name in ("object", "manifest"))

            class Interrupted:
                reads = 0
                def read(self, size):
                    self.reads += 1
                    if self.reads == 8:
                        # Several unique chunks have already been staged.
                        assert counts()[0] > baseline[0]
                        raise OSError("fixture read interrupted")
                    return hashlib.shake_256(str(self.reads).encode()).digest(size)

            baseline = counts()
            try:
                import_file(db, Interrupted())
            except OSError:
                assert counts() == baseline
            else:
                raise AssertionError("interrupted file was accepted")
            empty = import_file(db, io.BytesIO())
            assert empty["bytes"] == empty["references"] == 0
        blank = root / "empty-restored"
        cli("restore", empty["manifest"], blank)
        assert blank.read_bytes() == b""
        print("Interrupted source rolled back staged objects and manifest; empty file round-trip PASS")

        with closing(sqlite3.connect(pool)) as db:
            key = db.execute("SELECT id FROM object LIMIT 1").fetchone()[0]
            db.execute("UPDATE object SET data=zeroblob(length(data)) WHERE id=?", (key,))
            db.commit()
        failed = root / "must-not-appear"
        failures = [cli("restore", row["manifest"], failed, ok=False)
                    for row in (first, second) if key in manifest_refs(pool, row["manifest"])]
        assert failures and all(b"missing or invalid object" in err.stderr for err in failures)
        assert not failed.exists() and not list(root.glob(".efs-restore-*"))
        with closing(sqlite3.connect(pool)) as db:
            db.execute("UPDATE profile SET value=? WHERE value=?", (b"other", PROFILE))
            db.commit()
        assert b"pool profile mismatch" in cli("import", new, ok=False).stderr
        print("Damaged object leaves no published restore; mismatched pool profile refused PASS")


def manifest_refs(pool, manifest):
    from efs_manifest_pool import HEAD, REF
    with closing(sqlite3.connect(pool)) as db:
        raw = db.execute("SELECT data FROM manifest WHERE id=?", (bytes.fromhex(manifest),)).fetchone()[0]
    return {ref for _, ref in REF.iter_unpack(raw[HEAD.size:])}


if __name__ == "__main__":
    main()
