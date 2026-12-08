# Filesystem and Ring 3 namespaces

> **Historical design note.** For the implemented M91 state and its limits,
> see the [current storage guide](current-storage.md). The original proposal follows.


**Status:** full filesystem and Ring 3 namespace service are not implemented. The [M33 fixture](history/durable-storage-m33.md) proves bounded named-object storage and boot-pair commits on native VirtIO and NVMe. Namespace rights,
versioning and durable commits are contracts. The on-disk layout below is a
proposal, not a frozen format or a prerequisite for first block I/O.

## Namespace and write policy

- **Usermode** sees a curated live user namespace, not the agent's workspace
  or raw storage. **Agentmode** has its own persistent CoW workspace and
  cache, plus separate disposable, non-CoW scratch. Agent jobs receive only
  their own derived capabilities, not the whole agent namespace.
- The agent normally receives a read-only, pinned CoW snapshot of the
  appropriate user subtree. A write grant is explicit and scoped to its
  target and operation. Take and retain a pre-action snapshot before the
  first change. Stage the change against a named version; detect conflicting
  live writes before publication instead of silently overwriting them.
  A snapshot is not permission to publish and a writable grant does not make
  the original snapshot writable.
- Snapshots preserve a filesystem version, not process state or effects
  outside the filesystem. An application may need to quiesce for a
  semantically consistent snapshot. Restoring data does not unsend a
  message, undo an external write, or retract bytes an agent already read.
- Durable metadata is typed and versioned (for example object kind, content
  type and schema, logical identity and version, length, content hash, and
  provenance). Separate stored metadata from authority: only a service
  grant conveys rights. Persistent cache objects such as model weights are
  immutable after publication. Stage a complete candidate, verify its
  integrity and format, then publish a name or manifest atomically. Existing
  readers retain their pinned version while new readers see the replacement.
  Nothing durable may point into disposable scratch.

## Mapping into the CLI

The filesystem service resolves a bounded object view, not a raw logical
block address (LBA). Only the trusted storage path deals with block addresses.
Use an opaque `FileView` handle with exact offset/length, access mode,
pinned version, and lifetime. Start with checked reads into ordinary Luau
buffers. Later permit read-only, page-backed views via a host object with
bounds checks, not by treating a stock Luau `buffer` as a file mapping. If
write mapping is introduced, use separate staging or private CoW pages and an
explicit publish step, not writable aliases to committed pages. A live mapping
pins both the object version and relevant pages; revoke/unmap separately
from dropping the snapshot catalog entry. Already-copied bytes cannot be
revoked. Neither the interpreter nor JIT gains authority from a global
variable or from `_ENV`; the VM host binds scoped handles and the service
checks them at each operation. [Stock Luau buffer
API](https://luau.org/library/#buffer-library) · [Luau sandbox
embedding](https://luau.org/sandbox/)

For large immutable objects, prefer 2 MiB alignment and large-page-friendly
allocation when practical. This is an optimization, **not** a minimum
extent, I/O size, mapping requirement, or guarantee of huge pages. Ordinary
pages and unaligned views must work. A page-backed view can avoid a copy into
the VM heap; it does not make disk reads or accelerator transfers free. Actual
device assignment and DMA isolation are a later platform milestone, with
device-scoped mappings and suitable IOMMU support; CPU page protections alone
do not constrain device DMA. [x86 page sizes](https://docs.kernel.org/admin-guide/mm/hugetlbpage.html)
· [Linux VFIO isolation model](https://docs.kernel.org/driver-api/vfio.html)

## Candidate persistent layout

Use two alternating, independently checksummed superblock slots, each
naming one generation and its root manifest. This is redundancy for commits,
not one superblock per namespace. The manifest can select an object/namespace
tree, an extent allocation/reference tree, and a snapshot catalog. Give
scratch a separate allocation region, backed only by transient state; it can
be reset after a crash and must not be needed to mount the durable tree.

Write new data and metadata, flush them, write the inactive superblock
generation, then flush again before reporting a durable commit. This depends
on the negotiated device and backing store honoring the durability contract.
At mount, select the highest valid generation, falling back when publication
or required root metadata is incomplete. Keep the preceding recoverable root
and everything it references intact. Delayed reference updates and garbage
collection can run off the foreground path, but the allocator cannot reuse
anything reachable from either recoverable root, a retained snapshot, or a
pinned view. Persistent reclamation must resume safely after a crash. These
are proposed invariants, not a choice of B-tree encoding, checksum, or
reference-count algorithm. [Btrfs CoW transaction precedent](https://btrfs.readthedocs.io/en/latest/dev/dev-btrfs-design.html)

## Build order and checks

1. Keep the agreed Q35 target unchanged: modern VirtIO block, one polled
   split queue, read/write/flush against a reserved test region. Use the
   device's supported durability semantics and test rejection of a read-only
   state target. Do not block this milestone on a full filesystem, large pages,
   a VM port, or real hardware DMA. [VirtIO block
   operations](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html)
2. Prototype the durable layout on a host-side disk image. Inject interruption
   at each commit boundary, including a torn candidate superblock. Reopen the
   same backing image and verify an old or new complete object version, never
   a mix. Verify that scratch is discardable, and cannot back durable files.
3. Then connect namespaces, snapshot/write grants and mapped views. Test a
   denied write and a concurrent live edit, plus reading an old mapped version
   across publication, snapshot deletion, and GC. Boot-trial state rollback is
   a separate integration test; ordinary filesystem snapshots do not by
   themselves prove it.

For resident publication history and scoped restore, see [restore points](restore-points.md).
