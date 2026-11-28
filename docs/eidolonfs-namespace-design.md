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

The prototype keys each `efs_item` (see [`src/efs.h`](../src/efs.h)) by a
72-byte path, and the item holds its extent runs directly. The path is
therefore the object's identity: a rename is effectively a new object, one
object cannot have two names, and drafts, streams and scope are keyed by
name. That is acceptable for the bounded prototype. This design replaces it
at the namespace milestone.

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
traversal constraint, and the target's applicable grants. It never invents
permissions. A capability derived by resolution carries the intersected
constraint, so constraints narrow along a path and never widen.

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

## Open questions

- **Binding an existing object.** Binding an object into a directory that
  others can enumerate or resolve exposes it to them. Which object right
  should this require? Requiring the grant right is a candidate.
- **Unbinding the last name.** Unbinding never destroys an object directly;
  reclamation follows the retention references. Should an object whose last
  binding is removed enter a recovery root, and who holds the capability to
  that root?
- **The bound on recoverable objects.** Unreachable-but-recoverable objects
  need a bounded retention policy, or nothing is ever freed.

## First structural step at the milestone

Keep the current prototype bounds, and split `efs_item` into:

- an object record: object ID, kind, size and content references (the
  existing extent runs);
- a binding: parent directory ID, name and object ID.

This gives rename without changing identity, and multiple file bindings,
before any index work or broker changes. Moving broker `fs` dispatch from
paths to capabilities follows.
