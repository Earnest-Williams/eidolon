# EidolonFS namespace prototype

This is the first object/binding milestone, not a namespace service or a new
capability model. No broker, shell, worker command, or ordinary mount interface
activates it. Call `efs_namespace_enable` on a trusted, root-scoped draft and
commit normally. The previous generation remains readable as a legacy root
during conversion. Discarding or stopping before publication leaves the
published format and names unchanged.

## Model

- An object record holds identity, kind, size and extents. A binding holds
  a parent object ID, name, and target object ID. Fully qualified paths are
  cached projections used for bounded enumeration and serialization. Lookup
  resolves one parent/name pair at a time; data writes, dirty pages, and
  streaming target the object rather than a spelling of its name.
- `efs_identity` exposes IDs only from namespace-enabled views. IDs are
  monotonically allocated, **volume-local 64-bit numbers**, with root ID 1
  and zero reserved as absent. Published IDs are not reused in the forward
  history of a volume; restoring an older image also restores its counter.
  Recovery from a potentially newer damaged namespace publication leaves
  the surviving generation readable, but disables writes rather than
  allocating from its older counter. A verifiably older superblock whose
  bank was reused by an unpublished prepare does not require quarantine.
  An ID in an unpublished draft is provisional and can be reused after
  abort. These are not the design's final random 128-bit IDs, and are not
  interchangeable with them or an authority to access an object.
- `efs_rename` preserves identity and can move directory subtrees. It
  does not overwrite an existing destination or move a directory into itself.
  `efs_link` introduces another name only for a file in the **same directory**.
  The restriction also prevents moving one of several aliases across parents:
  scoped writes can't use a same-directory alias to change a different scope.
  Directory aliases, open-by-ID APIs, automatic grant changes, and worker
  namespace commands are deliberately absent.
- Removing a binding leaves data readable through any remaining binding.
  The existing generation, pin and reader-lease mechanisms keep their old
  views; reclamation still requires that no retained root owns the extents.
- Prototype limits remain 84 bindings, each drawn from the existing aggregate
  pathname bound (71 ASCII bytes excluding NUL), and the existing extent,
  draft, and media limits. Aliases consume binding slots but not object or
  extent slots. UTF-8, longer components, and per-directory policy are separate
  work.

## Format and compatibility

Legacy roots still decode to temporary internal IDs but retain the exact
prior wire layout on ordinary commits. The namespace feature uses v2
incompatible feature mask `0x4`, root header offset 28 marker 1,
and a little-endian 64-bit allocation watermark at offset 352. The existing
sorted leaf projection retains the full path and stores a target ID at
entry offset 92 and parent ID at 100. Only an object's first path in sort
order encodes its metadata and runs; later paths carry IDs with zero
metadata. Object and binding records are therefore separate in RAM, while
the v2 disk translation deliberately keeps the same slot size and geometry.
Archives carry their own root marker. New readers validate both modes; old
readers and inspectors refuse activated media rather than silently reducing
it to path-only semantics.

## Verification

`make check-efs` runs the host namespace fixture and independent inspector,
plus the existing host and Q35 tests. The new focused fixture covers
unpublished conversion, writes and streams through aliases, rename including
a directory move, scope confinement, committed remount, last-binding
removal, no ID reuse in published history, and old/new pins and exports.
An independent capacity check verifies 84 bindings across all four metadata
leaves and rejects a duplicate metadata row for a shared object. Existing
512-byte and 4096-byte Q35 runs exercise prior disk formats and native APIs,
not worker-side namespace activation.
