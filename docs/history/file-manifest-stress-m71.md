# M71: File-manifest correctness campaign

This tests the M70 host-only file pool. No EidolonFS guest, disk format,
or package-format change is involved.

The stateful campaign uses 24 deterministic seeds and 128 generated
file versions each. Operations include inserts, deletions, replacement,
truncate, duplication, empty content and repeated patterns, with sizes
around chunking thresholds. Each streaming feed varies its read sizes.
An independently implemented batch boundary/manifest oracle compares
exact reference order, lengths and hashes. The campaign checks new
versus reused bytes, exact restores and object/manifest counts. It
reopens each pool in batches, restores all distinct versions again and
checks SQLite's integrity report.

It also injects source read interruption and starts 16 subprocesses
that exit abruptly after staging objects in an open transaction. The
next connection verifies that the prior version survives, the incomplete
import does not appear, and a new import works. The M70 CLI suite adds
verified publication checks and the damaged-object case.

## Defect fixed

The stream restore API assumed a destination write accepted every byte.
It could report success after a short destination write. It now raises
an I/O error on the short write and closes the read transaction. A normal
destination can immediately retry. The CLI still uses staging, verifies
the whole file and only then publishes the destination. There is no
claim that a partial write to an arbitrary caller-owned stream can be
undone.

```sh
python3 tools/stress_efs_manifest_pool.py --seeds 24 --cases 128 --jobs 6
python3 tools/check_efs_manifest_pool.py
```

See [campaign](../../evidence/m71-manifest-stress/release.txt) and
[CLI regression](../../evidence/m71-manifest-stress/regression.txt).
This is workload and transaction correctness on the host prototype,
not a power-cut result for real NVMe or the native filesystem.
