# Current storage: blocks, files, objects and recovery

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md).

[Project status](../PROJECT-STATUS.md) · [Runtime and broker](current-runtime.md)
· [Next steps](current-roadmap.md)

Nothing on this page is a stable format or interface yet: see
[no compatibility commitments yet](current-verification.md#no-compatibility-commitments-yet).

## Device versus filesystem

Modern VirtIO block and native NVMe are distinct device paths. The
[early persistent fixture](durable-storage-m33.md) exercised a bounded named
object store on both. The current native Luau filesystem profile uses the
Q35 NVMe path, with completions by MSI-X interrupt by default since
[M102](nvme-irq-hpet-crash-m102.md); polling is a setting and the
fallback. It maps supported 512-byte and 4 KiB logical sectors
onto 4 KiB filesystem blocks; they are not two EidolonFS formats. The driver
has four queue pages and one transfer page. The filesystem receives copies
rather than issuing DMA into application mappings.

When a command becomes uncertain, the device's five frame grants are put in
quarantine. Revalidate the PCI function and observe a successful disable
before returning the old grants. A failed preflight or disable leaves them
held. Disabling bus mastering alone is not completion; a replacement can
have its own uncertain grants. Reattach the expected volume and complete
a durability fence before trusting receipt contents. See
[M72](nvme-reset-m72.md), [M73](nvme-reset-hardening-m73.md) and
[lease-backed storage](seed-backed-storage-m87.md). QEMU validates behavior
under the modeled faults, not SSD latency, wear or cache policy.

## EidolonFS and its limits

The resident FS has alternating checksummed root generations. Changes
stage into a bounded draft; new data and metadata are written and flushed
before the inactive superblock is published and flushed. A cold mount
validates recovery state and the expected media identity. A writable
adapter that cannot fence is not silently treated as a read-only mount.
The [read-only test](efs-write-protection-m83.md) uses a real read-only host
descriptor. [M95](native-write-protection-m95.md) separately boots from a write-protected emulated EFI device and verifies publication refusal on a write-protected NVMe namespace.

The [current declarations](../src/efs.h) bound paths to a 72-byte
field (at most 71 bytes plus terminator), metadata to 84 entries and 2,048 extent records, active dirty RAM
to 64 pages, and archived pins to four slots. These are prototype bounds,
not external API promises. Sequential object construction can exceed the
RAM draft window through the trusted bounded streaming API. Publication is
still explicit. A filesystem version handle, retained boot pin, open
reader lease, and RAM draft are four different references with different
lifetimes. See [M34](eidolonfs-m34.md), [M35](eidolonfs-m35.md),
[M36](eidolonfs-m36.md), and [M37](eidolonfs-m37.md).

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

The listing reads the committed namespace, not sealed or workspace drafts.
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
the number of bindings. That is negligible at the current limit of 84
entries per root. Larger metadata (for example tree-structured roots)
needs a cursor or a per-directory range before these commands scale with
it.

## Packages and content identity

- An installation has immutable versioned files and a catalog; checked
  activation evaluates the candidate in a fresh, scoped health worker
  before switching the catalog. Explicit package access and exact
  dependencies prevent convenient fallback to an unrelated active version.
  [Package basics](eidolon-packages-m42.md) ·
  [Checked activation](eidolon-package-health-m43.md) ·
  [Exact dependencies](exact-package-dependencies-m52.md) ·
  [Explicit access](explicit-luau-package-access-m68.md)
- Package payloads can share one whole immutable object. A content ID is
  the SHA-256 of decoded bytes. Raw, zero and LZ4 are storage encodings.
  Validate decompressed length before hashing and do not hand out a
  successful partial decode. Re-encoding replaces the physical selection
  transactionally without changing content identity; live readers and
  recoverable roots constrain reuse.
  [Shared objects](raw-package-objects-m47.md) ·
  [Bounded decoder](bounded-object-codecs-m48.md) ·
  [Re-encoding](transactional-object-recode-m49.md) ·
  [Verified package reads](verified-package-reads-m65.md)
- Native whole-object packages are not file-wide deduplication. The
  [chunking study](efs-chunking-study-m69.md) and the
  [host manifest pool](file-manifest-pool-m70.md) are opt-in evidence for
  future policies; [M71](file-manifest-stress-m71.md) adds stress coverage.
  Nothing in the host SQLite experiment defines the native disk format.
  Before importing real data, pin the pool's chunk parameters and golden
  boundaries. Compressors may emit different encodings; decoder output,
  hashes and chunk boundaries must remain exact.

## Workspaces, namespaces and mapping

The implemented boundary is a bounded, scoped service with controller
publication. [M105](native-workspaces-m105.md) retains a boot-local
pre-action view for one scoped, copy-on-write workspace. Full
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
