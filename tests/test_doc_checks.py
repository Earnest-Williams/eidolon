from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from doc_limits import FILES, Limits, rows


def run(script, root, *args):
    return subprocess.run([sys.executable, str(ROOT / "tools" / script), "--root", str(root), *args],
                          text=True, capture_output=True, check=False)


class GeneratedLimitsTests(unittest.TestCase):
    def test_mutations_require_regeneration(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            paths = {*FILES.values(), "src/settings.c", *(p for p, _ in rows(Limits(ROOT)).values())}
            for name in paths:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / name, root / name)
            check = lambda: run("doc_limits.py", root, "--check")
            baseline = check()
            self.assertEqual(baseline.returncode, 0, baseline.stderr)
            cases = (
                ("guest/launch.h", "GU_LAUNCH_CAPS_MAX", "docs/native-launch-contract.md",
                 "Startup capability table slots"),
                ("guest/launch.h", "GU_LAUNCH_MEMORY_MAX", "docs/native-launch-contract.md",
                 "Architectural maximum anonymous budget"),
                ("guest/launch.h", "GU_LAUNCH_TIME_FACTORY_MAX_MS", "docs/native-launch-contract.md",
                 "Factory maximum finite deadline"),
                ("src/efs.h", "EFS_ENTRIES", "docs/current-storage.md", "Entries per root"),
                ("guest/conversation.inc", "CONVERSATION_RECORDS", "docs/conversation.md",
                 "Records including conversation creation"),
                ("guest/model_link.h", "GU_MODEL_PROMPT_MAX", "docs/host-model-capability.md",
                 "Packed request"),
                ("shell/eid_package_limits.h", "PK_ACTIVE", "docs/current-storage.md",
                 "Active packages"),
                ("src/settings.c", "SET_STORAGE_INTERRUPTS", "docs/current-storage.md",
                 "Default NVMe completion mode"),
            )
            for source, name, dest, label in cases:
                with self.subTest(name=name):
                    old_value = next(v for path, table in rows(Limits(root)).values()
                                     if path == dest for k, v in table if k == label)
                    file = root / source
                    contents = file.read_text()
                    if source == "src/settings.c":
                        old = "SETTING_BOOL,1,0,1,0"
                        begin = contents.index(name)
                        at = contents.index(old, begin)
                        self.assertLess(at, contents.index("\n", begin))
                        contents = contents[:at] + old.replace("BOOL,1", "BOOL,0") + contents[at + len(old):]
                    else:
                        begin = contents.index("=", contents.index(name)) + 1
                        contents = contents[:begin] + "15555" + contents[contents.index(",", begin):]
                    file.write_text(contents)
                    stale = check()
                    self.assertNotEqual(stale.returncode, 0)
                    self.assertIn(f"Stale generated limits: {dest}", stale.stderr)
                    before = (root / dest).read_bytes()
                    generate = run("doc_limits.py", root)
                    self.assertEqual(generate.returncode, 0, generate.stderr)
                    expected = "| Default NVMe completion mode | Polling |" if source == "src/settings.c" else None
                    rendered = (root / dest).read_text()
                    if expected:
                        self.assertIn(expected, rendered)
                    self.assertNotIn(f"| {label} | {old_value} |", rendered)
                    self.assertNotEqual((root / dest).read_bytes(), before)
                    fresh = check()
                    self.assertEqual(fresh.returncode, 0, fresh.stderr)
                    self.assertEqual(run("doc_limits.py", root).returncode, 0)
                    self.assertEqual((root / dest).read_text(), rendered)


class LinkTests(unittest.TestCase):
    def test_targets_anchors_fences_and_historical_paths(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            subprocess.run(["git", "init", "-q", folder], check=True)
            target = root / "docs/history/old.md"
            target.parent.mkdir(parents=True)
            target.write_text("# A title\n\n## Référence\n\n## Référence\n\n<a id=\"manual\"></a>\n")
            readme = root / "README.md"
            good = (
                "[first](docs/history/old.md#référence)\n"
                "[second](docs/history/old.md#r%C3%A9f%C3%A9rence-1)\n"
                "[manual][target]\n\n[target]: docs/history/old.md#manual\n"
                "[absolute](https://github.com/Earnest-Williams/eidolon/blob/main/docs/history/old.md#a-title)\n"
                "[old revision](https://github.com/Earnest-Williams/eidolon/blob/d34db33/docs/old.md)\n"
                "`[literal](missing.md)`\n\n~~~txt\n[example](missing.md)\n~~~\n"
            )
            readme.write_text(good)
            subprocess.run(["git", "-C", folder, "add", "."], check=True)
            check = lambda: run("check_doc_links.py", root)
            checked = check()
            self.assertEqual(checked.returncode, 0, checked.stderr)
            readme.write_text(good + "[moved](docs/old.md)\n[bad](docs/history/old.md#missing)\n")
            bad = check()
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("missing repository target: docs/old.md", bad.stderr)
            self.assertIn("missing Markdown anchor: docs/history/old.md#missing", bad.stderr)


if __name__ == "__main__":
    unittest.main()
