"""Exercise receipt validation and byte-comparison outcomes without a rebuild."""

import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import check_native_build_repro as repro


class ReproReceipt(unittest.TestCase):
    def setUp(self):
        self.artifacts = {path: str(i) * 64 for i, path in enumerate(repro.ARTIFACTS)}
        self.baseline = {"schema": 2, "git_commit": "c" * 40, "source_sha256": "a" * 64,
                         "artifacts": self.artifacts, "observed_toolchain": {}}

    def decode(self, data):
        with tempfile.TemporaryDirectory() as tmp:
            receipt = Path(tmp) / "receipt.json"
            receipt.write_text(json.dumps(data))
            return repro.read_receipt(receipt)

    def test_git_and_legacy_receipts(self):
        self.assertEqual(self.decode(self.baseline), self.baseline)
        legacy = dict(self.baseline, schema=1)
        del legacy["git_commit"]
        self.assertEqual(self.decode(legacy), legacy)
        repro.check_source(legacy, None, legacy["source_sha256"])

    def test_unknown_schema_and_missing_artifacts(self):
        with self.assertRaisesRegex(ValueError, "schema"):
            self.decode(dict(self.baseline, schema=7))
        with self.assertRaisesRegex(ValueError, "both native artifacts"):
            self.decode(dict(self.baseline, artifacts={}))
        with self.assertRaisesRegex(ValueError, "valid Git commit"):
            self.decode(dict(self.baseline, git_commit="refs/pull/2/head"))

    def test_commit_mismatch_even_when_source_digest_matches(self):
        with self.assertRaisesRegex(ValueError, "different Git commits"):
            repro.check_source(self.baseline, "d" * 40, self.baseline["source_sha256"])

    def test_source_mismatch_even_when_commit_matches(self):
        with self.assertRaisesRegex(ValueError, "different source snapshots"):
            repro.check_source(self.baseline, self.baseline["git_commit"], "b" * 64)

    def test_matches_despite_toolchain_difference(self):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            repro.check_artifacts(self.baseline, self.artifacts, {"tools": {}})
        self.assertIn("ELF and EFI match; observed toolchain differs PASS", output.getvalue())

    def test_names_each_different_artifact_and_hash(self):
        changed = {path: "f" * 64 for path in repro.ARTIFACTS}
        with self.assertRaises(ValueError) as error:
            repro.check_artifacts(self.baseline, changed, {})
        for path, digest in self.artifacts.items():
            self.assertIn(f"{path}: baseline {digest}, local {changed[path]}", str(error.exception))


if __name__ == "__main__":
    unittest.main()
