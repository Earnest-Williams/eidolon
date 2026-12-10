#!/usr/bin/env python3
"""Load the Eidolon and Lub source trees into one EidolonFS volume with mkefs
and read every file back through the C filesystem and the inspector."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from inspect_efs import evaluate, export
import mkefs


def tracked(repo):
    names = subprocess.run(["git", "-C", str(repo), "ls-files", "-z"], check=True,
                           capture_output=True).stdout.split(b"\0")
    return [repo / name.decode() for name in names if name and (repo / name.decode()).is_file()]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--eidolon", type=Path, default=Path(__file__).resolve().parent.parent)
    ap.add_argument("--lub", type=Path, required=True)
    ap.add_argument("--reader", type=Path, required=True, help="efs-read-all binary")
    args = ap.parse_args()
    sources = {}
    for prefix, repo in (("/work/eidolon", args.eidolon), ("/work/lub", args.lub)):
        for path in tracked(repo.resolve()):
            sources[f"{prefix}/{path.relative_to(repo.resolve()).as_posix()}"] = path
    sizes = {name: path.stat().st_size for name, path in sources.items()}
    blocks = sum((n + mkefs.BLOCK - 1) // mkefs.BLOCK for n in sizes.values())
    blocks += mkefs.metadata_blocks(len(sources) * 2, len(sources)) + 64
    with tempfile.TemporaryDirectory(prefix="eidolon-trees-") as tmp:
        image = Path(tmp) / "trees.raw"
        chunks, extents = mkefs.plan(blocks, sizes, ())
        with image.open("wb") as out:
            out.truncate(blocks * mkefs.BLOCK)
            for at, data in chunks.items():
                out.seek(at * mkefs.BLOCK)
                out.write(data)
            for name, at, _count, _size in extents:
                out.seek(at * mkefs.BLOCK)
                out.write(sources[name].read_bytes())
        listing = subprocess.run([str(args.reader), str(image)], check=True, capture_output=True, text=True)
        read = {}
        for line in listing.stdout.splitlines():
            size, crc, name = line.split(" ", 2)
            read[name] = (int(size), int(crc, 16))
        expected = {}
        for name, path in sources.items():
            data = path.read_bytes()
            expected[name] = (len(data), mkefs.crc(data))
        missing = set(expected) - set(read)
        wrong = [name for name in expected if name in read and read[name] != expected[name]]
        assert not missing and not wrong and len(read) == len(expected), (sorted(missing)[:5], wrong[:5])
        with image.open("rb") as f:
            report = evaluate(f)
            assert report["selected"] == 1, report["selection_reason"]
            files = report["banks"][0]["files"]
            longest = max(sources, key=len)
            out = Path(tmp) / "longest"
            export(f, files[longest], out)
            assert out.read_bytes() == sources[longest].read_bytes()
        names = len(report["banks"][0]["files"])
    print(f"EFS trees: Eidolon and Lub, {len(sources)} files and {names - len(sources)} directories "
          f"({sum(sizes.values()) // 1024} KiB) in one volume, every file read back, longest path "
          f"{len(longest)} bytes PASS")


if __name__ == "__main__":
    main()
