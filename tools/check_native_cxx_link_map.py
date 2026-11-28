#!/usr/bin/env python3
"""Check that native ELF link maps resolve C++ archive members from the tree."""
import re
import sys
from pathlib import Path

RUNTIME = {"libstdc++.a", "libgcc_eh.a", "libgcc.a"}
REQUIRED = {"libstdc++.a", "libgcc_eh.a"}
BUNDLED = Path("vendor/native-cxx-gcc14")
if len(sys.argv) < 2:
    raise SystemExit("pass at least one native ELF linker map")
for name in sys.argv[1:]:
    paths = {Path(x) for x in re.findall(r"([^\s()]+\.a)\(", Path(name).read_text())}
    resolved = {p for p in paths if p.name in RUNTIME}
    unexpected = {p for p in resolved if p != BUNDLED / p.name}
    if unexpected or not REQUIRED.issubset({p.name for p in resolved}):
        raise SystemExit(f"{name}: missing or unexpected native C++ archive paths: {sorted(resolved)}")
print("Native C++ link maps: bundled runtime, no host archive members PASS")
