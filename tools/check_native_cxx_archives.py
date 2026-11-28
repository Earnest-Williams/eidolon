#!/usr/bin/env python3
"""Check the GCC runtime ABI inputs used by the first native compiler profile."""
import hashlib
from pathlib import Path
import sys

manifest, *archives = sys.argv[1:]
pins={name:sha for sha,name in
      (line.split() for line in Path(manifest).read_text().splitlines() if line.strip())}
paths=[Path(x) for x in archives]
if len(paths)!=len(pins) or {x.name for x in paths}!=pins.keys():
    raise SystemExit("native compiler requires the three recorded GCC 14 runtime archives")
for path in paths:
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest()!=pins[path.name]:
        raise SystemExit(f"native compiler runtime archive does not match the recorded build: {path.name}")
print("Native compiler C++ archive hashes verified")
