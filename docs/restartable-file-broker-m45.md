# M45: Restartable broker for scoped EidolonFS files

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md). This note describes the historical milestone.

M45 replaces the M44 counter workload with actual scoped file operations
in a separate Q35 profile. The seed, NVMe driver, and filesystem engine
remain resident. The same ring-3 client continues running as the broker
is stopped and replaced. The original counter profile remains available.

```sh
make -j8 OUT=build-m45 check-guest-broker-files
```

This runs the Clang/lld, QEMU and OVMF setup described in the
[C worker guide](guest-worker-m39.md), without a Luau dependency. The
serial interface in the fixture reads commands at `broker>`:

| Command | Meaning |
| --- | --- |
| `open logs/a` | Get a handle to the canonical name `/work/logs/a`. The parent directory must exist to create the file on first append. |
| `use 1`, `close` | Select a previously issued handle, or close the selected handle. |
| `stat` | Return the current file size. |
| `read 4096` | Read at an offset (default zero), up to 160 bytes. Bytes are returned in hex; zero bytes indicates end of file. |
| `append 17 text` | Append up to 160 bytes; report the size after that append. The serial fixture takes a single text token. |
| `query 17` | Fetch the original success receipt without reopening a file. |
| `swap good`, `swap bad` | Test promotion or rejection of an embedded replacement image. |
| `alive` | Report the still-running client's local step count and selected handle. |

The resident side derives scope from the client session, not the request,
and resolves only canonical relative paths under `/work`. An issued
handle names one file in the current broker epoch. It isn't a raw path,
and becoming stale doesn't grant authority to open a new file. At most
eight handles are live. Tokens never repeat within a boot; a cold boot
starts a new client session. There is no directory creation, rename,
unlink, or general write access in this profile.

## Publication and replay

The broker can propose a size and return authorized read data, but the
resident endpoint owns request validation, EFS staging and publication.
It verifies the broker's proposed size and handles the filesystem write
using the original bounded request, not new bytes or a path from the
broker. The proposed file append and the receipt are staged in **one**
EFS draft and published together. A receipt binds the request ID to the
SHA-256 of the canonical destination path and exact payload, and records
the original resulting file size. Retry using the same ID and operation
returns that original size without writing, even if a later append has
changed the file. Same ID and different file or payload returns
`conflict`.

The private receipt file is `/system/broker-file-receipts`, outside
the client's scope. Its format is `EIDBFS1\0` followed by up to 64
48-byte records: 8-byte little-endian request ID, 32-byte digest, and
8-byte little-endian result size. The digest covers `APPEND1\0`, an
8-byte little-endian canonical path length, that path without a final
NUL, and the raw append bytes. The ledger refuses new writes when
full; no receipt eviction or general client identity is attempted.
The serial client uses one namespace of IDs from 1 through 65,535.
The append limit is a 65,535-byte resulting file. A storage error is
not a definitive absent receipt; the resident commit path uses EFS
remount behavior to resolve uncertain publication.

## Verification and scope

Both 512-byte and 4 KiB QEMU NVMe geometries test a 22-byte append
spanning a 4 KiB boundary. The `before` suffix stops the broker after
staging and proves the disk is byte-identical, including no receipt.
The `after` suffix stops it after commit but before the reply; the
client stays up and can fetch a durable receipt. Tests include stale
and closed handles, refused out-of-scope paths, conflicting IDs,
wrong-output candidate rejection, compatible replacement, file creation,
complete independent exports and a second QEMU process proving cold
replay doesn't change a byte. These tests fault the broker, not the
storage device. This is a serialized, single-client proof, not a
general filesystem server or transparent retry of arbitrary operations.
