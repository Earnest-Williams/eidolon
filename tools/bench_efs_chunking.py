#!/usr/bin/env python3
"""Compare immutable content chunk policies without writing an Eidolon disk."""
import argparse
from dataclasses import asdict, dataclass
import hashlib
import json
from pathlib import Path
import time


KIB = 1024
PAGE = 4 * KIB
MASK64 = (1 << 64) - 1
GEAR = tuple(int.from_bytes(hashlib.sha256(b"eidolon-gear-study-1:" + bytes([i])).digest()[:8], "little")
             for i in range(256))
ROOT = Path(__file__).resolve().parent.parent


@dataclass(frozen=True)
class Policy:
    method: str
    target: int

    @property
    def name(self):
        return f"{self.method}-{self.target // KIB}K"

    def cuts(self, parts):
        """Absolute end offsets; feeding the same bytes in slices is identical."""
        stop, begin, h = 0, 0, 0
        minimum, maximum = self.target // 4, self.target * 4
        mask = self.target - 1
        for part in parts:
            if self.method == "fixed":
                stop += len(part)
                while stop - begin >= self.target:
                    begin += self.target
                    yield begin
                continue
            for x in part:
                stop += 1
                h = ((h << 1) + GEAR[x]) & MASK64
                span = stop - begin
                if span >= minimum and (h & mask == 0 or span == maximum):
                    yield stop
                    begin, h = stop, 0
        if begin < stop:
            yield stop

    def chunks(self, data):
        start = 0
        for end in self.cuts([data]):
            yield data[start:end]
            start = end


def payload(label, size):
    return hashlib.shake_256(label.encode("ascii")).digest(size)


def check_boundaries():
    data = payload("boundary-vector", 400 * KIB)
    golden = {
        16: [8927, 20348, 42176, 73337, 78234, 107108, 120216, 129265, 143597, 163070,
             198694, 233864, 257050, 263726, 310750, 328256, 335998, 346768, 371023, 383335,
             392386, 399232, 409600],
        64: [20348, 73337, 107108, 129265, 263726, 399232, 409600],
        256: [73337, 143597, 409600],
    }
    for size, expected in golden.items():
        policy = Policy("cdc", size * KIB)
        for stride in (511, 4096, 33333, len(data)):
            got = list(policy.cuts(data[i:i + stride] for i in range(0, len(data), stride)))
            if got != expected:
                raise AssertionError(f"{policy.name} boundary mismatch at input stride {stride}")
        if list(policy.cuts([b""])) or b"".join(policy.chunks(data)) != data:
            raise AssertionError(f"{policy.name} byte coverage mismatch")


def workloads(root):
    archive = (root / "vendor/luau-0.748.tar.gz").read_bytes()
    at = len(archive) // 2
    insertion = payload("insert", 211)
    binary = payload("binary", 2 * 1024 * KIB)
    patch = bytearray(binary)
    for pos in (64 * KIB, 506 * PAGE):
        patch[pos:pos + PAGE] = payload(f"patch:{pos}", PAGE)
    tree = {path.relative_to(root).as_posix(): path.read_bytes()
            for folder in ("src", "guest", "shell")
            for path in sorted((root / folder).rglob("*"))
            if path.is_file() and path.suffix in (".c", ".h", ".inl", ".S", ".cpp", ".ld")}
    edited = dict(tree)
    for name in sorted(tree)[::11]:
        edited[name] = b"/* a simulated revision */\n" + tree[name]
    sparse = bytearray(2 * 1024 * KIB)
    for off in range(0, len(sparse), 512 * KIB):
        sparse[off:off + 16 * KIB] = payload(f"extent:{off}", 16 * KIB)
    altered = bytearray(sparse)
    altered[128 * KIB:128 * KIB + PAGE] = payload("new extent", PAGE)
    file = lambda data: {"object": bytes(data)}
    return (
        ("same-archive", file(archive), file(archive)),
        ("archive-prefix-insert", file(archive), file(insertion + archive)),
        ("archive-middle-insert", file(archive), file(archive[:at] + insertion + archive[at:])),
        ("archive-append", file(archive), file(archive + insertion)),
        ("binary-two-4K-overwrites", file(binary), file(patch)),
        ("sparse-4K-write", file(sparse), file(altered)),
        ("eidolon-source-tree-edits", tree, edited),
    )


def round_block(size):
    return (size + PAGE - 1) // PAGE * PAGE


def index(policy, version):
    objects, refs = {}, []
    for path in sorted(version):
        data = version[path]
        offset = 0
        for chunk in policy.chunks(data):
            if not chunk or chunk != data[offset:offset + len(chunk)]:
                raise AssertionError("chunks did not reproduce original bytes")
            offset += len(chunk)
            key = hashlib.sha256(chunk).digest()
            refs.append(key)
            objects[key] = (len(chunk), not chunk.strip(b"\0"))
        if offset != len(data):
            raise AssertionError("chunks did not cover the file")
    return objects, refs


def measure(policy, case, before, after):
    start = time.perf_counter()
    old, initial = index(policy, before)
    new, refs = index(policy, after)
    missing = new.keys() - old.keys()
    new_bytes = sum(new[key][0] for key in missing)
    zero = sum(new[key][0] for key in missing if new[key][1])
    metadata = 64 * len(missing) + 40 * len(refs)
    payload_apart = sum(round_block(new[key][0]) for key in missing if not new[key][1])
    row = {
        "case": case, "policy": policy.name, "parameters": asdict(policy),
        "logical_bytes": sum(map(len, after.values())),
        "old_refs": len(initial), "new_refs": len(refs), "new_unique_objects": len(missing),
        "reused_from_previous_bytes": sum(new[key][0] for key in refs if key in old),
        "new_unique_bytes": new_bytes, "new_zero_bytes": zero,
        "estimated_metadata_bytes": metadata,
        "estimated_separate_alloc_bytes": payload_apart + round_block(metadata),
        "estimated_packed_alloc_bytes": round_block(new_bytes - zero + metadata),
        "host_scan_hash_seconds": round(time.perf_counter() - start, 6),
    }
    if case == "same-archive" and (new_bytes or row["reused_from_previous_bytes"] != row["logical_bytes"]):
        raise AssertionError("unchanged payload failed to deduplicate")
    return row


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--json", type=Path, help="write raw results as JSON")
    args = p.parse_args()
    check_boundaries()
    cases = workloads(ROOT)
    policies = [Policy("fixed", PAGE)] + [Policy(method, size * KIB)
                for method in ("fixed", "cdc") for size in (16, 64, 256)]
    rows = [measure(policy, case, before, after)
            for case, before, after in cases for policy in policies]
    if args.json:
        args.json.write_text(json.dumps(rows, indent=2) + "\n")
    print("case                         policy       reuse %     new KiB   packed KiB    refs")
    for row in rows:
        reuse = 100 * row["reused_from_previous_bytes"] / row["logical_bytes"]
        print(f'{row["case"]:29} {row["policy"]:10} {reuse:9.2f}'
              f'{row["new_unique_bytes"]/KIB:12.1f}{row["estimated_packed_alloc_bytes"]/KIB:13.0f}'
              f'{row["new_refs"]:8}')
    print(f"Chunking study: {len(cases)} workloads, {len(policies)} policies, golden boundaries, streamed-input parity and unchanged-content reuse PASS")


if __name__ == "__main__":
    main()
