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
- `efs_identity` returns the committed 128-bit random identity of the
  root directory or a bound object, independent of its name, extents, or
  volume-local locator. It also accepts a retained generation. IDs from a
  draft are provisional; legacy and former sequential views intentionally
  return `EFS_UNSUPPORTED` rather than an externally ambiguous ID.
- A trusted adapter binds an entropy provider with `efs_set_entropy` after
  mounting. It must fill the requested 16 bytes using a CSPRNG whose state
  does not rewind with the volume or machine snapshot. There is no clock,
  counter, weak PRNG or cached fallback. Activation and allocating a new object
  in random-ID mode refuse if entropy is missing or fails; zero or a
  collision with an object in a retained view is retried at most eight times.
  Since [M98](history/native-time-entropy-m98.md) the native kernel binds its
  health-tested RDSEED or RDRAND source after every mount, and the trusted
  `namespace enable` console command activates the mode inside Eidolon.
  Since M107, `tools/mkefs.py` formats new volumes with random 128-bit
  identities from the start (the host's `os.urandom`), so `namespace enable`
  is only needed for a volume made with `--positional-ids` or before that
  default. Creating an object on such a volume needs a trusted entropy
  source, which only the native kernel binds; images without one, and the
  check fixtures built for them by `mkefs.build_image`, keep positional IDs
  (`build_image(..., stable_ids=True)` opts in). A fresh volume whose other
  bank has never been written is not treated as a namespace recovery at
  mount: nothing was ever prepared there.
  An open read lease retains the object's ID even after both banks rotate.
  Renames, links, content edits and reads do not allocate identities. The
  bounded prototype cannot detect a collision with forgotten history;
  independence from rollback depends on fresh entropy.
- The volume still uses sequential 64-bit locators internally to join
  bindings and objects; never put locators in broker grants or receipts.
  The recovery quarantine stays in force when an alternate bank
  could witness a newer publication. A verifiably older superblock whose
  bank was reused by an unpublished prepare does not trigger quarantine.
  See [Recovery quarantine](#recovery-quarantine) for what it means and how
  to lift it.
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

Unactivated roots keep the exact prior wire layout on ordinary commits.
The former sequential namespace is still readable and keeps its wire layout
until explicitly upgraded. `efs_namespace_enable` enables random IDs from
either prior mode, allocating one for every canonical object and the root in
the same draft. A failed conversion leaves the draft unchanged; older pins
and retained roots keep their original format and content, with no conversion
of old sequential references.

V2 incompatible bits `0x4 | 0x8` require root header offset 28 marker 2.
The root's random ID occupies bytes 360–375. Bytes 352–359 retain the
internal locator watermark. The existing leaf projection keeps target and
parent locators at offsets 92 and 100; its first row for each object stores
the raw 16-byte ID at offset 108. Alias rows must keep those bytes and the
metadata zero. The root and every canonical object must have distinct,
nonzero IDs; adjacent complete random-mode banks must agree on the identity
of surviving objects. Archive roots carry their own marker. A random-mode
archive must agree with the live banks and other retained archives on
identity history. Copies of a generation must match after decoding in
every namespace mode, regardless of physical metadata placement. Conflicting
archives are not offered for reads and the mount becomes read-only.
Consistent pre-activation archives remain readable. The offline inspector
refuses extraction, even with an explicit generation, if it cannot select
a valid volume history. Geometry,
extent capacity, and guest/broker wire protocols are unchanged. Readers
without support for bit `0x8` refuse switched media, not fall back silently
to the older bank.

The timestamps feature ([M99](history/eidolonfs-timestamps-m99.md)) is orthogonal
to the namespace modes. It adds incompatible bit `0x10`, root word bit
`0x100` with the publication time at offset 376, and created and modified
times at row offsets 124 and 132, which alias rows must leave zero.

## Recovery quarantine

### What it is

A namespace-enabled volume keeps two superblocks, each pointing at its own
root bank, and alternates between them on every commit. If one superblock
or its root bank is damaged, mount uses the other, surviving generation.
On a volume without the namespace feature that is the end of it. On a
namespace volume the mount cannot prove that the damaged copy never held
a newer, published generation, whose object identities might have been
recorded somewhere. Rather than risk handing those identities out again,
it mounts the surviving generation **read-only**. This is the recovery
quarantine.

The most common cause is ordinary: power is lost while a commit is writing
its superblock, and that write is torn. Media damage to a superblock or
root bank has the same effect. The surviving generation is intact and
readable throughout. Remounting does not clear the quarantine, because the
damaged copy is still there.

### What accepting the survivor does

Accepting the surviving generation republishes it, unchanged, as the next
generation. That commit overwrites the damaged superblock and root bank
with valid ones, so every later mount sees two valid, adjacent generations
and is writable as normal. File contents, names, and object identities in
the surviving generation are preserved exactly.

**It permanently discards whatever the damaged side held.** After a power
cut during a commit, that is the interrupted commit, which never completed,
so nothing that had been published is lost. After media damage it may be
the most recent completed commit: the changes it made are gone, and the
volume continues from the generation before it. If anything outside the
volume recorded identities from that lost generation, they no longer refer
to anything. Object identities are random 128-bit values, so new objects
will not collide with them. As a precaution the internal locator counter is
also moved past any value a still-readable damaged root shows.

### How to lift it

For a disk image, use the host command, built by `make check-efs-host` as
`build/host/efs-recover`:

```
efs-recover IMAGE                      # report only; never writes the image
efs-recover --accept-surviving IMAGE   # accept the survivor, then verify
```

The report names the surviving generation and explains the state. Exit
status is 0 for a writable volume, 2 for a quarantined one, 3 when the
volume is read-only for another reason or acceptance is refused, and 1 for
usage or I/O errors.

**Stop any VM using the image first.** `--accept-surviving` takes an
exclusive lock on the whole image, using the same open-file-description
locks QEMU takes on images it has open, and holds it until it finishes. If
another process holds any lock on the image, it refuses with exit status 1
and writes nothing. The lock also stops a VM from opening the image during
recovery. Report mode never writes, so it only warns that the image is in
use and its report may be out of date. Images opened without locking
(QEMU's `locking=off`) cannot be detected. `--accept-surviving` remounts afterwards and succeeds
only if the volume is then writable. It is safe to repeat: on a volume that
is not quarantined it reports the state and changes nothing. The image is a
raw EFS volume of 4096-byte blocks starting at block 0, the same form
`tools/inspect_efs.py` reads.

Trusted resident code uses the API directly:

- `efs_namespace_quarantined(f)` reports whether a mount is in recovery
  quarantine.
- `efs_namespace_accept_surviving(f, hook, arg)` accepts the survivor. It
  requires a mounted, writable device and no open draft or stream. The hook
  behaves as in `efs_commit`. If it is stopped before publication the
  volume stays quarantined. If it fails during publication, remount as
  after any uncertain commit: the volume is then either writable or still
  quarantined, never half-recovered, and a later attempt can try again.

It is maintenance, never a worker operation. No broker, shell, or worker
command exposes it in this milestone.

### What it does not lift

Acceptance applies only to the recovery quarantine, and refuses:

- **Pin damage.** A retained pin that is damaged or disagrees with the
  volume's identity history is a different problem. The volume stays
  read-only and the report says so.
- **Read-only feature flags** set on the volume.
- **Former sequential-ID volumes.** Their IDs were sequential and may have
  been handed out beyond the volume, so reusing their counter after a lost
  publication is exactly the risk the quarantine exists for. Copy their
  contents to a new volume instead.

## Verification

`make check-efs` runs the host namespace fixture and independent inspector,
plus the existing host and Q35 tests. The new focused fixture covers
unpublished conversion, writes and streams through aliases, rename including
a directory move, scope confinement, committed remount, last-binding
removal, a full-image rollback with the locator reused but the ID changed,
atomic refusal when entropy is absent or fails, bounded zero/collision
retries, sequential format upgrade, and old/new pins and exports. Recovery
quarantine tests tear a commit's superblock write and damage a published
root bank, then check that each quarantines, that a stopped acceptance
leaves the quarantine, that acceptance restores writes with contents and
identities intact across remounts, that a volume without the namespace
feature is never quarantined, and that pin damage and sequential-ID volumes
are refused. Further tests cover a torn activation commit, whose legacy
survivor accepts and can be activated again, and the locator watermark
being raised past the lost root, including after an interrupted
acceptance. `tools/check_efs_recover.py` runs `efs-recover` end to end on
a quarantined image: report mode leaves it byte-identical, acceptance is
refused while another process holds a QEMU-style lock and then makes the
image writable, and the independent inspector decodes the result.
An independent capacity check verifies 84 bindings across all four metadata
leaves and rejects a duplicate metadata row for a shared object. Existing
512-byte and 4096-byte Q35 runs exercise prior disk formats and twice cold
mount an independently built random-ID image to check its exact identity and
contents. The host test uses the Linux CSPRNG. Native allocation, the
kernel entropy adapter and the guest activation command arrived later, in
[M98](history/native-time-entropy-m98.md), which tests them on Q35. Broker grants
remain unwired.
