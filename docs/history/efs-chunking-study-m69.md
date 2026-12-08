# M69: EidolonFS chunking study

This milestone compares policies for a future immutable, general
filesystem object pool. It does not change the EidolonFS disk format,
the current whole-payload package pool, or any QEMU boot image.

The host harness compares fixed 4/16/64/256 KiB and gear-hash
content-defined chunking (CDC) with 16/64/256 KiB mask targets. The CDC
candidate uses minimum target/4 and maximum target×4, so the 64 KiB
candidate spans 16–256 KiB except for a file's tail. Target means mask
parameter, not a guaranteed average. SHA-256 of decoded bytes identifies
an object. Chunk boundaries are checked against golden end offsets over
one deterministic sample per CDC target, and the exact boundaries must
match when fed in slices of 511, 4,096, or 33,333 bytes.

Fixtures use the vendored Luau archive, a checkout's C/C++/assembly and
linker sources, a reproducible synthetic binary and sparse file. No user
file contents or disk images are needed. Reuse below measures bytes of
the new version that were already present as complete chunks in the
baseline version.

| Workload | Fixed 16 KiB | Fixed 64 KiB | CDC 16 KiB | CDC 64 KiB | CDC 256 KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 211 B inserted at archive start | 0.00% | 0.00% | 99.80% | 98.63% | 93.74% |
| 211 B inserted mid-archive | 49.82% | 48.88% | 98.35% | 97.66% | 87.54% |
| 211 B appended to archive | 99.64% | 99.64% | 98.48% | 97.97% | 88.81% |
| Two aligned 4 KiB binary overwrites | 98.44% | 93.75% | 97.73% | 89.66% | 82.69% |
| One 4 KiB sparse write | 99.22% | 96.88% | 96.88% | 87.50% | 50.00% |
| Source-tree edits | 93.68% | 93.68% | 93.68% | 93.68% | 93.68% |

For the 64 KiB comparison, a prefix insertion drops new payload from
3,404 KiB with fixed blocks to 47 KiB with CDC. But the two aligned
overwrites cost 128 KiB fixed versus 212 KiB CDC, and the sparse edit
costs 64 KiB fixed versus 256 KiB CDC. CDC 16 KiB reuses more on this
archive but generated 177 references after the prefix edit, versus 52
for CDC 64 KiB. None of these tests are broad enough to select a
filesystem-wide default.

The model reports new unique logical payload, reference counts and two
estimated allocations. It assumes 64 bytes per new object entry and 40
bytes per reference in the next manifest. Separate allocations round each
new nonzero object to 4 KiB; packed rounds the combined payload and
metadata. Both omit all-zero payload, assume no compression otherwise,
and exclude real index-tree, reachability, transaction and allocator
overhead. These are **not** physical writes, latency, or SSD-wear
measurements. Python scan times are informational only.

## Recommendation

Carry CDC 64 KiB mask target into the next file-manifest prototype for
edited sequential files. Keep fixed chunks and existing 4 KiB CoW as
comparisons for scratch, random updates and sparse data. Small files
should be benchmarked against whole-file identity and packed allocation.
Compare immutable reference counts, bytes written, metadata and restore
cost on the same workload before freezing a policy. The golden vectors
describe the candidate tested here; they are not a commitment to ship
its parameters. No real pool should be created until its chunking
policy and boundary vectors are explicitly versioned.

```sh
python3 tools/bench_efs_chunking.py --json chunk-results.json
```

See [summary](../../evidence/m69-chunking/summary.txt),
[measurements](../../evidence/m69-chunking/results.json), and
[repeatability](../../evidence/m69-chunking/repeat.txt).
