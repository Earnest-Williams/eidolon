#!/usr/bin/env python3
"""Verify that the verdict requires one real terminal per case."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from release_gate import extract, matrix, select, validate


class Gate(unittest.TestCase):
    def test_repository_register_is_valid(self) -> None:
        # The gate validates the register before running anything, so an
        # invalid register (such as a check no claim lists) fails every job.
        register: Path = Path(__file__).resolve().parents[1] / "docs/release-register.json"
        matrix(register.read_text(encoding="utf-8"))

    def setUp(self):
        self.check={"expect":{"512":r"case 512: PASS","4096":r"case 4096: PASS"}}

    def run_fixture(self, script):
        run=subprocess.run([sys.executable,"-c",script],capture_output=True,text=True,check=False)
        return validate(self.check,run.returncode,run.stdout+run.stderr)

    def test_all_profiles(self):
        self.assertTrue(self.run_fixture("print('case 512: PASS\\ncase 4096: PASS')")["passed"])

    def test_zero_exit_missing(self):
        result=self.run_fixture("print('case 512: PASS')")
        self.assertFalse(result["passed"])
        self.assertEqual(result["profiles"]["4096"]["result"],"missing")

    def test_nonzero_even_with_both_markers(self):
        self.assertFalse(self.run_fixture("print('case 512: PASS\\ncase 4096: PASS'); raise SystemExit(7)")["passed"])

    def test_skip_duplicate_and_zero_exit_failure(self):
        for extra in ("case 4096: SKIP","case 4096: PASS","case 4096: FAIL"):
            base="case 512: PASS\ncase 4096: PASS\n"+extra
            self.assertFalse(self.run_fixture(f"print({base!r})")["passed"])

    def test_archive_isolated(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            path=root/"fixture.zip"
            with ZipFile(path,"w") as z:
                z.writestr("eidolon-os/Makefile","archived")
            self.assertEqual((extract(path,root/"unpack")/"Makefile").read_text(),"archived")
            with ZipFile(path,"a") as z:
                z.writestr("eidolon-os/../escape","bad")
            with self.assertRaises(ValueError):
                extract(path,root/"rejected")
            self.assertFalse((root/"rejected"/"escape").exists())

    def test_select_subset_in_register_order(self):
        doc={"checks":{"a":{},"b":{},"c":{}}}
        self.assertEqual(select(doc,None),["a","b","c"])
        self.assertEqual(select(doc,["c","a","c"]),["a","c"])
        with self.assertRaises(ValueError):
            select(doc,["a","missing"])


if __name__=="__main__":
    unittest.main(verbosity=2)
