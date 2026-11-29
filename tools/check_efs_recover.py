#!/usr/bin/env python3
"""Check efs-recover end to end on a quarantined image from the C fixture.

Report mode must leave the image byte-identical and exit 2 with
instructions. --accept-surviving must make it writable (exit 0), a second
report must say writable, a second acceptance must find nothing to accept,
and the independent inspector must decode the recovered image with the
surviving file intact.
"""

from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any, BinaryIO, Callable, cast

import inspect_efs

# The independent inspector is untyped; bind the two calls used here to
# explicit signatures.
evaluate = cast(Callable[[BinaryIO], dict[str, Any]], inspect_efs.evaluate)
export = cast(Callable[[BinaryIO, dict[str, Any], Path], None], inspect_efs.export)


def run(tool: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(tool), *args], capture_output=True, text=True, check=False
    )


def need(
    ok: bool, what: str, result: subprocess.CompletedProcess[str] | None = None
) -> None:
    if not ok:
        detail: str = f"\n{result.stdout}{result.stderr}" if result is not None else ""
        raise SystemExit(f"efs-recover check failed: {what}{detail}")


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("tool", type=Path)
    p.add_argument("image", type=Path, help="quarantined image written by check_efs")
    a = p.parse_args()

    with TemporaryDirectory(prefix="eidolon-recover-") as tmp:
        image: Path = Path(tmp) / "volume.raw"
        shutil.copyfile(a.image, image)
        before: str = digest(image)

        r = run(a.tool, str(image))
        need(r.returncode == 2, "report should exit 2 for a quarantined volume", r)
        need(
            "QUARANTINED" in r.stdout and "--accept-surviving" in r.stdout,
            "report should explain the quarantine and the command",
            r,
        )
        need(digest(image) == before, "report mode modified the image")

        r = run(a.tool, "--accept-surviving", str(image))
        need(
            r.returncode == 0 and "writable" in r.stdout, "acceptance should succeed", r
        )
        need(digest(image) != before, "acceptance did not write the image")

        r = run(a.tool, str(image))
        need(
            r.returncode == 0 and "writable" in r.stdout,
            "recovered image should report writable",
            r,
        )

        r = run(a.tool, "--accept-surviving", str(image))
        need(
            r.returncode == 0 and "Nothing to accept" in r.stdout,
            "a second acceptance should find nothing to accept",
            r,
        )

        with image.open("rb") as f:
            report: dict[str, Any] = evaluate(f)
            selected: int | None = report["selected"]
            need(
                selected is not None,
                f"inspector selected no generation: {report['selection_reason']}",
            )
            valid: list[dict[str, Any]] = [b for b in report["banks"] if b["valid"]]
            need(len(valid) == 2, "both banks should be valid after acceptance")
            gen: dict[str, Any] = next(b for b in valid if b["generation"] == selected)
            need(
                "/keep/file" in gen["files"],
                "surviving file missing from the selected generation",
            )
            out: Path = Path(tmp) / "file.out"
            export(f, gen["files"]["/keep/file"], out)
            need(out.read_bytes() == b"survives", "surviving file content changed")
            need(
                "/keep/new" not in gen["files"],
                "the interrupted commit's file should be gone",
            )

    print("efs-recover: report is read-only, quarantine lifted, inspector agrees PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
