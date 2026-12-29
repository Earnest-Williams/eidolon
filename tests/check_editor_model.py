#!/usr/bin/env python3
"""Run the actual editor module and its tests in the pinned host Luau VM."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
module = (ROOT / "shell/editor.luau").read_bytes()
tests = (ROOT / "tests/check_editor.luau").read_bytes()
source = b"return (function(...)\n" + tests + b"\nend)((function()\n" + module + b"\nend)())"
result = subprocess.run([sys.argv[1]], input=str(len(source)).encode() + b"\n" + source,
                        capture_output=True, check=True, timeout=30)
tag, encoded = result.stdout.strip().split(b" ", 1)
message = bytes.fromhex(encoded.decode()).decode(errors="replace")
if tag != b"ok" or not message.endswith(" PASS"):
    raise SystemExit(f"editor model: {tag.decode()}: {message}")
print(message)
