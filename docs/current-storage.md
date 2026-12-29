# Current storage: blocks, files, objects and recovery

The guarantees (durability, exactly-once commits, receipts, scope, concurrency and crashes) are stated in the [storage contract](storage-contract.md). For the lineage mechanism, see [M103 storage lineage](history/eidolonfs-lineage-m103.md).

[Project status](../PROJECT-STATUS.md) · [Runtime and broker](current-runtime.md)
· [Next steps](current-roadmap.md)

Nothing on this page is a stable format or interface yet: see
[no compatibility commitments yet](current-verification.md#no-compatibility-commitments-yet).

## Device versus filesystem

Modern VirtIO block and native NVMe are distinct device paths. The
[early persistent fixture](history/durable-storage-m33.md) exercised a bounded named
object store on both. The current native Luau filesystem profile uses the
Q35 NVMe path. The default completion mode is listed below and can be
changed with `storage.interrupts`. See [M102](history/nvme-irq-hpet-crash-m102.md). It maps supported 512-byte and 4 KiB logical sectors
onto 4 KiB filesystem blocks; they are not two EidolonFS formats. The driver
has four queue pages and one transfer page. The filesystem receives copies
rather than issuing DMA into application mappings.

When a command becomes uncertain, the device's five frame grants are put in
quarantine. Revalidate the PCI function and observe a successful disable
before returning the old grants. A failed preflight or disable leaves them
held. Disabling bus mastering alone is not completion; a replacement can
have its own uncertain grants. Reattach the expected volume and complete
a durability fence before trusting receipt contents. See
[M72](history/nvme-reset-m72.md), [M73](history/nvme-reset-hardening-m73.md) and
[lease-backed storage](history/seed-backed-storage-m87.md). QEMU validates behavior
under the modeled faults, not SSD latency, wear or cache policy.

## EidolonFS and its limits

The resident FS has alternating checksummed root generations. Changes
stage into a bounded draft; new data and metadata are written and flushed
before the inactive superblock is published and flushed. A cold mount
validates recovery state and the expected media identity. A writable
adapter that cannot fence is not silently treated as a read-only mount.
The [read-only test](history/efs-write-protection-m83.md) uses a real read-only host
descriptor. [M95](history/native-write-protection-m95.md) separately boots from a write-protected emulated EFI device and verifies publication refusal on a write-protected NVMe namespace.

These are prototype bounds, not external API promises.

<!-- BEGIN GENERATED LIMITS: storage -->

| Limit | Value |
| --- | --- |
| Filesystem block | 4 KiB |
| Path field, including terminator | 128 bytes |
| Maximum streamed object | 16 GiB |
| Entries per root | 16,384 |
| Extent records | 32,768 |
| Dirty RAM draft pages | 64 |
| Further draft pages kept for the publication receipt | 2 |
| Archived boot pins | 4 |
| Open file leases | 64 |
| Shared leased extent records | 4,096 |
| Default NVMe completion mode | MSI-X interrupt |

<!-- END GENERATED LIMITS: storage -->

### On-disk layout (format 3, L6)

Block 0 and the last block hold the two superblocks (`EIDFS003`). Each
names one of two root headers, blocks 1 and 2, and the commits alternate
between them. A root header (`EFSROOT3`) carries the generation, the
namespace and history fields, and the index pointers of three
copy-on-write trees: bindings ordered by path, objects ordered by locator,
and extent runs ordered by object and logical block. Each tree is one
level of index blocks (`EFSINDX3`, 253 pointers each, at most 16) over
leaf blocks (`EFSBIND3` 28 bindings, `EFSOBJS3` 63 objects, `EFSRUNS3`
169 runs). Every pointer carries the child's checksum and record count,
and every block its generation and tree, so a misplaced or stale block
is refused, not read.

A publication rewrites only the leaves whose records changed, the index
blocks above them and the root header. Unchanged leaves stay shared with
older roots and pins. In a 10,000-file volume a one-file write or rename
writes 3 metadata blocks of 762, and a create or unlink 7
(`make check-efs-scale`). Allocation uses an occupancy bitmap built from
every retained root and pin, so no block is shared between a live tree and
a new one. Data never takes the last `min(32, data blocks / 8)` free
blocks; they are kept so that a full volume can still publish deletions.

The trees have no fixed size on disk. The resident filesystem holds at
most 16,384 bindings and objects and 32,768 extent runs, and mounts
volumes of up to 2<sup>22</sup> blocks (16 GiB); a stream is bounded by
the free space of the volume. It keeps three roots in full: the mounted
one, the draft, and a slot for whichever other retained root was read
last (the previous generation, a pin or the directory snapshot) or for
the publication being prepared. The others are kept as headers, with a
block map and a set of identity prefixes each, and are decoded from disk
when read; a snapshot therefore keeps its metadata blocks as well as the
payload of the files it can read. The whole mount object is about
16.5 MiB.

Paths are 128 bytes in the filesystem and on the controller console, but
the ring-3 mailbox and directory-listing entries keep their 72-byte
fields: they are the ABI that Lub's Eidolon platform is built against
([ABI pin](lub-convergence.md)). A program therefore names paths of up to
71 bytes, and a listing leaves out names longer than an entry holds. `make check-efs-trees` loads the Eidolon and
Lub source trees, about 1,240 files, into one volume with `mkefs` and
reads every file back through the C reader and the inspector.
`make check-efs-fuzz` mutates the metadata of a volume that uses every
feature, resealing most mutations so that the structural checks, not the
checksums, decide, and checks that whatever mounts shares no block between
runs and metadata; CI runs eight shards of 20,000 checksum-valid
mutations.

A draft may fill all 64 pages (256 KiB) and still publish. The receipt
that joins it in the same generation has its own two pages, which ordinary
writes cannot take; a write past the 64 is refused when it is made, not
at publication.

Sequential object construction can exceed the
RAM draft window through the trusted bounded streaming API. Publication is
still explicit. A filesystem version handle, retained boot pin, open
reader lease, and RAM draft are four different references with different
lifetimes. See [M34](history/eidolonfs-m34.md), [M35](history/eidolonfs-m35.md),
[M36](history/eidolonfs-m36.md), and [M37](history/eidolonfs-m37.md).

### List a committed directory from the controller

At the native `eidolon>` prompt, `ls` lists `/work`, `ls /` lists the root,
and `ls /work/project` lists a named directory. Each line shows the entry
kind, byte size (zero for directories), and base name, in filesystem name
order. Only immediate children are listed. The final count distinguishes
an empty directory from a refusal. Paths use EidolonFS's absolute,
case-sensitive spelling; a file, missing path or malformed path is refused.

Add `--ids` before the path, or use `ls --ids` for `/work`, to show the
object ID that each name currently resolves to. This is a stable EidolonFS
object ID, not a content hash or an access handle. A committed rename
changes the name, not the ID. A volume without random object identities
shows `id=unavailable`; any other failure to resolve an ID shows
`id=refused rc=NN` with the filesystem's code, so the two are never
confused.

The listing reads the committed namespace, not sealed or working copy drafts.
It neither opens a file nor changes the volume, and adds no worker
filesystem authority.

### Find a committed name from the controller

Use `find NAME` when you know a name but not its directory. It matches one
exact, case-sensitive basename against committed bindings anywhere on the
mounted volume and reports every matching file or directory's absolute
path. It does not interpret glob patterns, inspect contents, or search
unpublished drafts. It adds no worker authority. Without a mounted,
committed volume it refuses like `ls`: `find NAME refused rc=NN`.

Both commands walk every committed binding on the volume, and each step
restarts from the first binding, so their cost grows with the square of
the number of bindings. That is negligible at the current entries-per-root limit. Larger metadata (for example tree-structured roots)
needs a cursor or a per-directory range before these commands scale with
it.

## Packages and content identity

<!-- BEGIN GENERATED LIMITS: packages -->

| Limit | Value |
| --- | --- |
| Maximum package label bytes | 16 |
| Maximum file name bytes | 24 |
| Files per package | 8 |
| Dependencies per package | 8 |
| Package views per worker | 32 |
| Active packages | 12 |
| Per-file source | 64 KiB |
| Combined package source | 128 KiB |

<!-- END GENERATED LIMITS: packages -->

- An installation has immutable versioned files and a catalog; checked
  activation evaluates the candidate in a fresh, scoped health worker
  before switching the catalog. Explicit package access and exact
  dependencies prevent convenient fallback to an unrelated active version.
  [Package basics](history/eidolon-packages-m42.md) ·
  [Checked activation](history/eidolon-package-health-m43.md) ·
  [Exact dependencies](history/exact-package-dependencies-m52.md) ·
  [Explicit access](history/explicit-luau-package-access-m68.md)
- Package payloads can share one whole immutable object. A content ID is
  the SHA-256 of decoded bytes. Raw, zero and LZ4 are storage encodings.
  Validate decompressed length before hashing and do not hand out a
  successful partial decode. Re-encoding replaces the physical selection
  transactionally without changing content identity; live readers and
  recoverable roots constrain reuse.
  [Shared objects](history/raw-package-objects-m47.md) ·
  [Bounded decoder](history/bounded-object-codecs-m48.md) ·
  [Re-encoding](history/transactional-object-recode-m49.md) ·
  [Verified package reads](history/verified-package-reads-m65.md)
- Native whole-object packages are not file-wide deduplication. The
  [chunking study](history/efs-chunking-study-m69.md) and the
  [host manifest pool](history/file-manifest-pool-m70.md) are opt-in evidence for
  future policies; [M71](history/file-manifest-stress-m71.md) adds stress coverage.
  Nothing in the host SQLite experiment defines the native disk format.
  Before importing real data, pin the pool's chunk parameters and golden
  boundaries. Compressors may emit different encodings; decoder output,
  hashes and chunk boundaries must remain exact.

## Working copies, namespaces and mapping

The implemented boundary is a bounded, scoped service with controller
publication. [M105](history/native-workspaces-m105.md) retains a boot-local
pre-action view for one scoped, copy-on-write working copy. Full
Usermode/Agentmode separation, durable pre-action restore points, a
general CoW RAM sandbox layer, file views with huge-page
backing, and model-weight mappings are design directions. DMA transfers
data into memory; a disk sector is not itself an application or GPU
virtual mapping. The [historical filesystem design](filesystem.md)
explains proposed namespaces and mapping contracts. An opt-in
[namespace prototype](eidolonfs-namespace-prototype.md) exists; if a
namespace volume mounts read-only after a power cut or damage, see its
[recovery quarantine](eidolonfs-namespace-prototype.md#recovery-quarantine)
section, which explains how to lift it with `efs-recover`. The agreed
[namespace design](eidolonfs-namespace-design.md) settles object identity,
name bindings and capability rules for the future namespace milestone; it
is not implemented.
