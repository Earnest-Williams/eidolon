# M34: EidolonFS v1

> Historical release: use the M34 archive to build v1. Current builds use [EidolonFS v2](eidolonfs-m35.md).

Native, original format. This is a separate data volume; it is not the FAT ESP
and has not replaced the OS-generation selector or the M33 object store. The
filesystem runs in the guest after `ExitBootServices`. The Q35 test build
only claims the configured emulated QEMU NVMe controller at `00:06.0`, scans
active namespaces, and requires a unique candidate with a recognizable superblock
and valid geometry. No autoformat. The memory/host-block implementation in the
tests speaks the same 4 KiB block callback ABI as NVMe. A 4 KiB transfer maps to
one 4 KiB native sector or eight 512-byte sectors in one NVMe command.

## Implemented

- Explicit directories, ordinary file creation, sparse offset reads and writes,
  enumeration, and unlink (empty directories only). The root directory is
  implicit. One writer, no concurrent kernel/interrupt callers.
- A directory-scoped RAM workspace. Its draft sees its own writes; the base
  continues to see the prior generation. Scope checks are component-aware.
  A partial write reads only the affected old page into RAM. A full-page write
  skips that read. Untouched file runs remain shared. Discard performs no
  persistent writes; no metadata or data journalling is needed for discarded
  work. This is a filesystem view, not process isolation: native code and any
  caller holding an unrestricted mount handle must still be isolated elsewhere.
- Commit copies dirty pages and the bounded draft index to unused disk areas,
  flushes, publishes the new root by writing the inactive superblock, then
  flushes again. Blocks referenced by either accepted root are protected from
  reuse. On recovery, validate both superblocks and the reachable metadata,
  select the newest valid generation, and fall back to the older one after
  bad metadata. Read errors fail closed rather than assuming the unreadable
  root owns no blocks. A write/flush error after issuing writes invalidates
  the in-memory mount; remount to resolve what persisted. In particular,
  failure of the final flush does not prove that publication failed.
- An independent host formatter can pack read-mostly files into one contiguous
  run at a 2 MiB or 1 GiB-aligned **volume byte offset**. That alignment is a
  placement option, not a change to the filesystem block size, a claim about
  NAND placement, or a mapping into memory. Ordinary writes can split an extent.

## Volume format (all integers little-endian)

Superblocks are at filesystem blocks 0 and last (not physical namespace-sector
numbers). Only block 0 is populated by formatting; subsequent commits alternate.
CRC32C at offset 4092 covers bytes 0–4091 of every superblock, root, and leaf.
Reserved bytes are zero; no on-disk struct casts. The metadata banks occupy
blocks 1–5 and 6–10 respectively: one index root followed by up to four leaves.
Data starts at 11 and ends before the final superblock.

| Node / record | Fields in byte order |
|---|---|
| Superblock | 8-byte `EIDFS001`, u32 version=1, u32 block size=4096, u64 volume blocks, u64 generation, u64 index block, reserved |
| Index | `EFSROOT1`, u64 generation, u32 leaf count, u32 file/directory entry count, u64 reserved, then (72-byte first key, u64 leaf block) pairs |
| Leaf | `EFSLEAF1`, u64 generation, u32 leaf ordinal, u32 record count, u64 reserved, then up to 21 records |
| Record (192 B) | 72-byte null-padded absolute path, u64 byte length, u32 kind, u32 run count, up to six runs of (u32 file block, u32 count, u64 volume block), reserved |

Index/leaf records are sorted by absolute path. Missing logical blocks are read
as zero. Stored EOF padding must be zero. Runs cannot overlap inside a generation.
Sharing across the current and previous root is tracked by reachability, not by
persisted mutable reference counts. Generation numbers do not wrap. When both
roots are valid they must differ by exactly one generation. CRC is for accidental
metadata corruption, not authentication. There is no general data checksum or
redundancy beyond the two generations of metadata.

## Limits and next interfaces

The two-level index is rebuilt in the inactive bank on commit; it is not a
general incremental B+ tree. This v1 caps volumes at 84 named entries, six
extents per file, 71 ASCII path bytes, and 64 dirty pages (256 KiB) per
transaction. Large imported contiguous files are representable, but ingesting
large files from inside the guest needs a streaming insertion/reservation API.
The RAM workspace overlays one scope in place on commit; it does not create
multiple independently committed branch roots. No concurrent or named snapshot
handles, permission model, portable VFS mount registry, or OS migration yet.

The next boundary is a versioned handle API, not global path authority.
`fs.sandbox`, `fs.commit`, and `fs.discard` should map to directory capabilities
with quotas, with the Luau host selecting whether persistence is authorized.
A durable intent ring should only record explicitly permitted checkpoints, not
speculative workspace writes. Design it as redo: seal and flush a complete
transaction before acknowledging it; a published superblock must pin the
highest applied transaction ID before reclaiming log space. Ring replay must be
idempotent and tested at wraparound before enabling batching. No ring or xattr
index is implemented in this milestone; the superblock's reserved bytes cannot
be repurposed without a format revision.

For `fs.map_weights`, on NVMe the page tables map **RAM**, not device LBAs.
The intended no-extra-copy path is to pin read-only mapping pages, DMA into
those same pages, then make them visible only after completion. This needs
a VM/frame allocator, mapping lifetime and snapshot/extent pinning, async
multi-page PRP/SGL I/O, safe DMA ownership, and IOMMU support as applicable.
Huge mappings also need appropriate physical backing and CPU virtual alignment.
GPU-local mappings require a separate device-specific DMA/residency path.
None of those are implied by aligned placement. The current NVMe adapter has
one polled request in flight and uses a bounce page.

## Run

```sh
make OUT=build-efs check-efs
python3 tools/mkefs.py weights.raw --blocks 4096 \
  --file /models/tiny.gguf=./tiny.gguf --align /models/tiny.gguf=2M
```

Increase `--blocks` to hold the input and chosen alignment. The command creates
a **new regular image path** using exclusive creation; no existing image or
device is opened for writing. The integration fixture edits a known demo
volume produced by `tools/check_efs.py`; it is not an interactive shell.

The QEMU oracle checks both generations byte-for-byte, confirms only dirty data
pages were copied, cold-mounts after a kill between durability fences, tests
discard and damaged metadata, and uses both NVMe sector sizes (with a decoy NSID
in the 4 KiB case). The host test exercises ordered/volatile backing models
and failed writes/flushes, repeated reuse, and mutated metadata under ASan/UBSan.
This is emulation and a fault model, not a physical power-loss test.
