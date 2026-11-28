# EidolonFS namespace design: objects, names and capabilities

> **Status: agreed design, not implemented.** This note records the
> architectural decisions for the future namespace milestone. Nothing here
> describes current behaviour. For what EidolonFS does today, see the
> [current storage guide](current-storage.md). Do not start implementing this
> independently of the [roadmap](current-roadmap.md); the invariants are
> settled now because they become expensive to change once the disk format
> hardens.

## The rule

EidolonFS objects have persistent identities independent of names, content
and storage locations. Directory bindings provide names. Capabilities
authorise operations. Name resolution cannot amplify authority. Files may
have multiple bindings; directories have at most one live parent binding.
Historical object states are accessible through retained filesystem
generations.

## Where the current prototype stands

The first structural step is delivered as an opt-in prototype; see the
[namespace prototype](eidolonfs-namespace-prototype.md). Object records and
name bindings are separate (see [`src/efs.h`](../src/efs.h)), renaming
preserves identity, and writes and streams target objects. It departs from
this design in bounded ways that the prototype note records: object IDs are
sequential 64-bit numbers (see [Object IDs](#object-ids)), extra names are
limited to the same directory, and the 71-byte full-path bound still
applies. Volumes that do not enable the feature keep path-keyed semantics.

## Identities

These are distinct, and none substitutes for another.

| Concept | Answers | Notes |
| --- | --- | --- |
| Object ID | Which persistent object is this? | Random 128-bit. Survives renames, content changes and reboots. |
| Name binding | Where can somebody find it? | `(parent directory ID, name) → object ID`. |
| Capability | What may this holder do with it? | Runtime authority issued by the broker. |
| Version | Which state of the object is this? | Logically `(object ID, generation)`. |
| Content ID | Which exact immutable bytes are these? | SHA-256 of decoded bytes, as today. |
| Disk location | Where are the bytes stored? | Visible only to the trusted storage path. |

An object can have several names, no name, several capabilities with
different rights, and a succession of versions with different content.
Renaming changes a binding, editing changes content references, and
granting changes who may act. None of these changes the object's identity.

## Decisions

### Object IDs

- Object IDs are random 128-bit values. Randomness avoids collisions and
  stops IDs revealing creation order or counts.
- **Authorisation never depends on an ID being secret.** A guessable ID is
  useless without a grant. Knowing an ID establishes nothing.
- The mutable object ID is distinct from the content ID. Editing a file
  does not change its identity.
- **Precondition: random 128-bit IDs before anything outside the volume
  records an object ID.** The prototype allocates sequential, volume-local
  64-bit IDs, which is acceptable only while IDs stay within trusted
  resident code. Two properties of a counter break once broker grants,
  receipts, publication records or any other durable state outside the
  volume refer to objects:
  - Restoring an older image rewinds the counter, so objects created after
    the restore can receive IDs that the abandoned history already used.
    A record held elsewhere would then name a different object.
  - Sequential IDs reveal creation order and counts to anyone who sees
    them.

  The switch must therefore land before the broker or any grant model
  stores object IDs, together with a format change that cannot be read as
  the prototype's 64-bit IDs.

### Capabilities are the native access mechanism

- Native programs act on objects through capabilities. Paths are a way to
  discover objects, not the fundamental interface. A path is a query
  against a namespace, not an intrinsic property of a file.
- A program that already holds a capability uses it directly with no name
  resolution, so another process reorganising the namespace cannot break
  its reference.
- Path operations remain first-class conveniences for people and for
  compatibility personalities, built over the object model.
- A capability is not a persistent identity. The broker keeps durable grant
  records and issues capabilities scoped to a session or sandbox. A
  serialised handle never becomes permanent authority by itself (the same
  pattern as [M93 receipt rotation](native-receipt-retention-m93.md)).

### Rights

Rights fall into three groups:

- **Directory rights:** enumerate, resolve, bind, unbind, rename.
- **Object rights:** read content, modify content, inspect metadata, grant
  access.
- **Traversal constraints:** the maximum authority that can be derived
  through a particular directory capability.

Resolution intersects the caller's authority, the directory capability's
traversal constraint, and the publication records for that binding (see
[Authority and lifecycle](#authority-and-lifecycle)). It never invents
permissions. A capability derived by resolution carries the intersected
constraint, so constraints narrow along a path and never widen.

Directories carry no ambient grants. A directory may advertise which rights
are normally available through it, but advertising confers nothing.

The groups are independent, which allows:

- enumerating names without being able to read the objects;
- a drop box, which permits binding new objects but not enumerating or
  reading existing ones;
- a directory capability that acts as a confined namespace root, with no
  reliance on textual path restrictions.

### Directories

- A directory is an object with its own capabilities and its own state in
  each generation.
- An ordinary directory has **at most one** live parent binding. A newly
  created, unbound directory has zero.
- The parent relationship lives in the namespace's binding and index
  structures, not in a field of the directory object. `..` is a property of
  the resolution path, so a capability to a subdirectory cannot climb to its
  parent.
- Cycles are prohibited. Binding or moving a directory beneath itself or any
  of its descendants is refused. The single-parent rule alone does not
  prevent this, so it is checked by walking ancestors through the binding
  index.
- Files may have multiple bindings. Organising objects under several
  parents is the job of views (below), not extra directory bindings.

### Transactions

Namespace bindings live in the same copy-on-write root as object records
and are published by the same superblock commit. A rename, a cross-directory
move (which changes two directories) and any index entries are therefore
atomic and cannot disagree. A snapshot captures the namespace as it stood in
that generation.

### Versions

An object's state is versioned by filesystem generation. Historical states
remain accessible only while the corresponding generation is retained.
`(object ID, generation)` is a logical version identifier, not a promise of
indefinite per-object history. Resolving an old version requires its
historical root, or equivalent version data, to be retained. A separate
per-object version table is deferred until per-object retention is needed,
for example pre-action snapshots of single files that outlive their
generation.

A version refers to *content*. Today that means extent runs. A version may
later refer to chunk manifests, but this design does not commit ordinary
files to content-addressed or deduplicated storage; that remains subject to
the measurements described in the [chunking study](efs-chunking-study-m69.md).

### Names

- A name component is validated UTF-8, at most 255 bytes.
- A name contains no control characters: C0 controls (U+0000–U+001F,
  including tab and newline) and DEL (U+007F) are refused, as on Windows.
  This rules out the class of tooling failures that tabs and newlines in
  filenames cause on Unix. Other characters Windows reserves, such as `:`
  or `*`, are not refused by the native namespace; a compatibility
  personality that needs those restrictions applies them itself.
- Comparison is exact-byte and case-sensitive, with no implicit
  normalisation in the store. Case folding and normalised matching, where
  wanted, belong to the query layer.
- Names are unique within a directory.
- The 255-byte limit is a prototype policy, not part of object identity or a
  structural limit. Path length stops mattering once resolution proceeds one
  component at a time.
- Object records contain no filename. A display title, where wanted, is
  object metadata supplied by an application or the Usermode presentation
  layer, separate from binding names.
- Compatibility personalities that need legacy byte-oriented names map them
  in their own layer; the native namespace stays UTF-8.

### Retention and reclamation

Objects are kept alive by references of different kinds, modelled
separately rather than reduced to one reference count:

| Reference | Character |
| --- | --- |
| Namespace binding | Durable |
| Open lease | Temporary |
| Snapshot or retained generation | Versioned |
| Pin | Explicit retention obligation |
| Workspace root | Durable root for an agent's unnamed objects |

This lets the system say why an object is retained: reachable from a
durable root, held only by an open lease, preserved by a snapshot, or
blocked by active I/O. Unreachable does not mean immediately disposable;
recoverability is part of the design.

### Views and sandbox isolation

- The namespace must be able to expose different views of the same
  underlying objects to different sandboxes **without granting those
  sandboxes access to one another's bindings or authority.** This is what
  connects EidolonFS to Usermode, Agentmode and per-sandbox OS
  personalities.
- Durable directory bindings are distinct from derived views such as search
  results, agent workspaces and semantic collections. Derived views do not
  become durable bindings, which keeps embeddings and retrieval algorithms
  out of the physical format.

## Deferred

- Glob acceleration beyond ordered per-directory range scans. Ordering
  bindings by `(parent ID, name bytes)` makes a prefix glob within a
  directory a range scan.
- A global name index, substring index and tag queries.
- Vector or semantic lookup.
- Automatic display-title generation.
- Full POSIX semantics, which belong in a compatibility layer.
- A per-object version table.

## Authority and lifecycle

Discovering an object and acquiring authority over it are different things.
A directory is less a container of files than a controlled interface through
which objects can be discovered and capabilities obtained.

### Settled principles

1. **Binding confers no object access.** Binding an existing object requires
   the bind right on the destination directory and a `LINK` right on the
   object. `LINK` is narrower than `GRANT` and delegates nothing.
2. **Publishing access is a separate, explicit operation.** A publication
   record states which rights may be derived through a binding. Creating one
   requires the publisher to hold each of those rights with the authority to
   delegate it. Binding and publication may be performed atomically for
   convenience, but they remain distinct records.
3. **Publication derives from the publisher's authority.** If the
   publisher's own authority over the object is revoked, publications
   derived from it are revoked too. Changing what a directory advertises
   never changes what existing publications confer.
4. **Names and metadata are disclosed only according to namespace-view
   permissions.** An unauthorised resolve reveals at most what the view's
   permissions allow, at most the name and kind, not size, type or
   timestamps.
5. **Unprivileged resolution does not expose raw object IDs.** It returns an
   opaque reference scoped to a session, a directory view and an
   authorisation context, which the broker translates. Such references do
   not survive sessions. Durable access goes through workspace bindings and
   durable grant records, consistent with capabilities not being persistent
   identities.
6. **A sandbox cannot infer the identity or existence of objects outside its
   authorised view through namespace operations.** Within a deliberately
   shared view, some correlation is inherent: if both sides may see a mutable
   object, each sees the other's changes.
7. **Existence-hiding is consistent across operations.** A missing name and
   an unauthorised one produce the same externally observable result
   (error, metadata and enumeration behaviour) unless the caller holds the
   directory's enumerate right. Timing side channels and storage-accounting
   channels, such as shared free space or quota, are not claimed to be closed
   by the prototype.
8. **Unbind, release and destroy are different events.** Unbind removes a
   namespace entry. Release gives up a capability or lease. Destroy is an
   explicit request to end the live object.
9. **Destruction has three stages, reported truthfully:**
   - *Logical destruction:* no new operations can be authorised, and the
     object leaves the live namespace. This is atomic with a CoW commit.
   - *Revocation completion:* outstanding operations have been drained or
     terminated, and their authority can no longer be exercised.
   - *Physical reclamation:* storage becomes reusable once retention
     obligations permit.

   An asynchronous destroy returns a receipt that states which stage has
   been reached. It never reports success while old capabilities remain
   usable. Bytes already read cannot be recalled.
10. **Ownership, accounting and access are distinct.** Every object has an
    accountable owning principal. Recovery belongs to, and is charged to,
    the owner's domain, never the domain of whoever removed the last
    binding. Being accountable for an object's storage does not imply
    permission to read it; recovery access needs its own authorisation.
11. **Recovery domains are per principal or workspace,** never one global
    directory, and each needs a separate capability to inspect.
12. **Retention is bounded, and the absence of recovery retention does not
    imply secure erasure.** CoW generations keep bytes until they are
    reclaimed, and an NVMe device may retain overwritten blocks internally.
    A policy that withholds recovery means "not offered for recovery", never
    "erased".

### How the current prototype bears on revocation

Ordinary writes are already drafts that only the controller can publish
([M91](native-broker-fs-m91.md)), and committed-file reader leases can
already become stale (`EFS_STALE`). Revocation completion for storage
operations therefore reduces to refusing publication of drafts against a
logically destroyed object and invalidating its reader leases. The hard
cases are mappings and DMA, which are not delivered and already need their
own revocation designs.

### Provisional answers, pending the grant model and recovery policy

- **Temporary unnamed objects** are reclaimed when their final lease ends,
  unless explicitly retained. Leases end at reboot, so such objects do not
  survive one. An agent that needs intermediate data to persist anchors it
  in its workspace root.
- **Previously named objects** enter the owner's recovery domain after
  losing their final binding, subject to the namespace's retention policy.
- **Pinned or snapshotted objects** are kept according to their explicit
  obligations.
- **Objects whose policy forbids recovery** skip the recovery domain, with
  the erasure caveat in principle 12.
- **Retention budgets:** each recovery domain has a finite retention limit
  and storage budget, deterministic eviction, and explicitly defined
  behaviour when the budget is exhausted. No universal number of days.
- **Combined resolve and authorise:** the operations are separate in the
  model, but the broker performs them in one call and returns a usable
  capability when allowed. `open()` does not need an extra round trip.

### Left to implementation milestones

- The representation of publication records.
- The revocation protocol, including cascade through delegated
  publications.
- Exact retention budgets and eviction order.
- Who, by default, may access a recovery domain beyond its owner.
- Per-object encryption keys, which genuine erasure would require.

## First structural step at the milestone

**Delivered as an opt-in prototype** (PR #6; see the
[namespace prototype](eidolonfs-namespace-prototype.md)). Within the current
prototype bounds, `efs_item` is split into:

- an object record: object ID, kind, size and content references (the
  existing extent runs);
- a binding: parent directory ID, name and object ID.

This gives rename without changing identity, and multiple file bindings,
before any index work or broker changes. Next, in order: random 128-bit
IDs (the precondition under [Object IDs](#object-ids)), then moving broker
`fs` dispatch from paths to capabilities.
