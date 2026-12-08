# M70: Immutable file-manifest prototype

This opt-in experiment runs on the host and writes to an explicitly
selected SQLite database. It is not part of the native filesystem or
the QEMU guest and does not change either disk format.

Each import streams the file through the M69 64 KiB-target CDC
candidate, with 16–256 KiB normal chunk bounds. The profile marker fixes
the algorithm, boundaries and hash for this experiment. Raw objects
are named by SHA-256 of their bytes. A manifest names the profile,
entire file digest and length through its hashed envelope, plus an
ordered list of object digests and lengths. Manifests are addressed by
their own SHA-256. Reference lists are limited to 16,384 entries.

Imports publish new objects and their manifest in one SQLite
transaction. Already-present content is verified and reused. Restore
checks the manifest, each object length and digest, and the whole
file digest. The CLI stages output beside the destination and publishes
only a complete, verified file; it does not overwrite existing files.
Durability of the host restore directory across power loss is not
claimed. There are no mutable file names, reachability collection,
compression or native EidolonFS mount behavior in this prototype.

```sh
python3 tools/efs_manifest_pool.py --pool demo.sqlite import version1.bin
python3 tools/efs_manifest_pool.py --pool demo.sqlite import version2.bin
python3 tools/efs_manifest_pool.py --pool demo.sqlite restore MANIFEST_SHA256 restored.bin
python3 tools/check_efs_manifest_pool.py
```

The test stores the vendored archive and a version with a 211-byte
prefix insertion. The variants share 3,438,233 of 3,485,975 bytes
(98.63%), and independent processes restore both exactly. The stored
object IDs match the union of both ordered manifests' referenced IDs.
A repeat import adds no objects. The tests also check an interrupted
source, a damaged object, a mismatched profile, an empty file, and an
existing restore destination. See [verification](../../evidence/m70-manifest-pool/verification.txt).

The next step is to decide how a native EidolonFS transaction would publish
a file manifest and its object references together, then prove cold
recovery and reachability with the real storage model. Do not adopt these
experimental parameters as a global default.
