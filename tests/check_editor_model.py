#!/usr/bin/env python3
"""Run the actual editor module and its tests in the pinned host Luau VM."""

from pathlib import Path
import subprocess
import sys

ROOT: Path = Path(__file__).resolve().parents[1]


def main() -> None:
    module: bytes = (ROOT / "shell/editor.luau").read_bytes()
    tests: bytes = (ROOT / "tests/check_editor.luau").read_bytes()
    source: bytes = b"return (function(...)\n%s\nend)((function()\n%s\nend)())" % (
        tests,
        module,
    )
    result: subprocess.CompletedProcess[bytes] = subprocess.run(
        [sys.argv[1]],
        input=b"%d\n%s" % (len(source), source),
        capture_output=True,
        check=True,
        timeout=30,
    )
    tag: bytes
    encoded: bytes
    tag, encoded = result.stdout.strip().split(b" ", 1)
    message: str = bytes.fromhex(encoded.decode()).decode(errors="replace")
    if tag != b"ok" or not message.endswith(" PASS"):
        raise SystemExit(f"editor model: {tag.decode()}: {message}")
    print(message)


if __name__ == "__main__":
    main()
