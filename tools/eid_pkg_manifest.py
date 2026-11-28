#!/usr/bin/env python3
"""Build canonical EIDPKG1 or EIDPKG2 text from an explicit set of local files."""
import argparse
import hashlib
from pathlib import Path
import re
import sys

LABEL = re.compile(r"[a-z0-9][a-z0-9._-]{0,15}", re.ASCII)
FILE = re.compile(r"[a-z0-9][a-z0-9._-]{0,23}", re.ASCII)
FILE_CAP = 65536
TOTAL_CAP = 131072


def manifest(name, version, entry, files, deps=None):
    if not LABEL.fullmatch(name) or not LABEL.fullmatch(version):
        raise ValueError("invalid package name or version")
    if not 1 <= len(files) <= 8 or entry not in files or not entry.endswith(".luau") or not files[entry]:
        raise ValueError("provide 1 through 8 files including a nonempty .luau entry")
    if b"\0" in files[entry]:
        raise ValueError("entry must be NUL-free Luau source")
    if sum(map(len,files.values())) > TOTAL_CAP:
        raise ValueError("package exceeds 128 KiB")
    rows = ["EIDPKG1" if deps is None else "EIDPKG2", f"name {name}", f"version {version}", f"entry {entry}"]
    if deps is not None:
        deps = sorted(deps)
        if len(deps) > 8 or len({d[0] for d in deps}) != len(deps):
            raise ValueError("at most eight distinct dependency names")
        for dep, ver, digest in deps:
            if not LABEL.fullmatch(dep) or dep == name or not LABEL.fullmatch(ver) or not re.fullmatch(r"[0-9a-f]{64}",digest):
                raise ValueError("expected dependency NAME VERSION SHA256, with a different name")
            rows.append(f"dep {dep} {ver} {digest}")
    for leaf, payload in sorted(files.items()):
        if not FILE.fullmatch(leaf) or leaf == "manifest" or len(payload) > FILE_CAP:
            raise ValueError(f"invalid package file or file exceeds 64 KiB: {leaf}")
        rows.append(f"file {len(payload)} {hashlib.sha256(payload).hexdigest()} {leaf}")
    return ("\n".join(rows)+"\n").encode("ascii")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("name")
    p.add_argument("version")
    p.add_argument("entry",help="entry basename, e.g. main.luau")
    p.add_argument("files",type=Path,nargs="+")
    p.add_argument("--strict",action="store_true",help="emit EIDPKG2, even with no dependencies")
    p.add_argument("--dep",action="append",nargs=3,metavar=("NAME","VERSION","SHA256"),default=None)
    a=p.parse_args()
    files={}
    try:
        if len(a.files)>8:
            raise ValueError("at most eight files")
        for file in a.files:
            if not file.is_file() or file.name in files:
                raise ValueError(f"expected distinct regular file basenames: {file}")
            with file.open("rb") as f:
                files[file.name]=f.read(FILE_CAP+1)
        sys.stdout.buffer.write(manifest(a.name,a.version,a.entry,files,a.dep if a.dep is not None else [] if a.strict else None))
    except (OSError,ValueError) as e:
        p.error(str(e))


if __name__=="__main__":
    main()
