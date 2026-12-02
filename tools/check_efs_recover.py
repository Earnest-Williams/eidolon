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
import fcntl
import hashlib
import os
import struct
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


# Linux open-file-description locks, as QEMU takes on images it has open.
# The constants are stable kernel ABI; Python does not name them everywhere.
F_OFD_SETLK: int = 37
F_RDLCK: int = 0
FLOCK: str = "hhxxxxqqixxxx"  # struct flock on x86_64 Linux


def hold_vm_style_lock(path: Path) -> int:
    """Open the image and take a shared lock on one byte, like QEMU."""
    fd: int = os.open(path, os.O_RDWR)
    fcntl.fcntl(fd, F_OFD_SETLK, struct.pack(FLOCK, F_RDLCK, os.SEEK_SET, 100, 1, 0))
    return fd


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

        holder: int = hold_vm_style_lock(image)
        try:
            r = run(a.tool, "--accept-surviving", str(image))
            need(
                r.returncode == 1 and "in use" in r.stderr,
                "acceptance must refuse an image another process has locked",
                r,
            )
            need(digest(image) == before, "refused acceptance modified a locked image")
            r = run(a.tool, str(image))
            need(
                r.returncode == 2 and "in use" in r.stderr,
                "report should warn about a locked image",
                r,
            )
        finally:
            os.close(holder)

        r = run(a.tool, "--accept-surviving", str(image))
        need(
            r.returncode == 0 and "writable" in r.stdout, "acceptance should succeed", r
        )
        accepted_stdout: str = r.stdout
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
                gen.get("lineage_since") == selected and
                gen.get("lineage") not in (None, "0" * 32) and
                gen["lineage"] in accepted_stdout,
                "recovery tool and inspector do not agree on the new lineage",
            )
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

    print(
        "efs-recover: report is read-only, locked image refused, quarantine lifted, inspector agrees PASS"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
