# The storage contract

**Status: specification of current behaviour, 23 December 2026.** This
page states what the default native image (`guest-native-source`:
resident EidolonFS on Q35 NVMe, the restartable broker, controller
publication) promises about stored data. The tests named after each rule
check the code against it; a rule that has no test says so. When this
page and the code disagree, the disagreement is a bug in one of them, to
be settled by changing one on purpose. Like everything else here it
binds no later version ([no compatibility commitments](current-verification.md#no-compatibility-commitments-yet)).

Terms. A **generation** is one published root of the volume. A **draft**
is the single set of uncommitted changes the resident holds for a mount.
The **controller** is the trusted console code; only it publishes. A
**client** is anything in ring 3: a Luau worker, a stored program, the
broker. An **operation ID** is the decimal number given to `commit`, and
a **lineage** is the 128-bit history token reported by `lineage`
([M103](history/eidolonfs-lineage-m103.md)). An outcome is **committed**,
**failed** (not applied, safe to retry) or **unknown**
([lifecycle states](lifecycle-states.md)).

## 1. Durable

1. A change is durable when, and only when, the publication that contains
   it has returned success. Publication writes the new data blocks and
   tree blocks, issues an NVMe Flush and waits for it to complete, then
   writes the inactive superblock and flushes again. Success is the
   second flush completing (`commit` in `src/efs.c`).
2. Before the first write of a publication, a refusal (space, extents,
   entries, lineage, a stale draft) leaves the volume byte-for-byte
   unchanged and the outcome **failed**.
3. A failure after the first write makes the outcome **unknown** and the
   mount unusable until it is remounted. A cold mount then shows either
   the old generation or the new one, never a mixture: every tree block
   carries its generation and checksum, and mount takes the newest
   superblock whose root validates.
4. Durability is only as good as the device's Flush. Eidolon assumes a
   completed Flush means the preceding writes are on stable media. It
   cannot detect a device that acknowledges and then loses writes, or a
   whole volume restored from an older copy.

*Checked by* `check-efs-host` (cuts at every write and flush),
`check-native-time-host` (a receipted commit cut at every write and
flush, under a lost and a failed flush), `check-guest-native-time` (a
draft cut before publication does not survive a fresh VM), and
`check-guest-native-write-protection`. Rule 4 is an assumption and is
not tested.

## 2. Exactly once

Exactly once means: an operation ID is applied at most once, and its
outcome can always be learned without applying it again.

1. Only the controller publishes, and only through `commit [ID]`,
   `workspace publish ID` and the interactive `:commit`. A client can
   stage and seal a draft, never publish one.
2. A receipt is written in the same draft as the data it describes, so
   both become visible in one generation or neither does.
3. Before publishing, `commit ID` looks the ID up. A surviving receipt
   with the same digest is reported and nothing is written. A receipt
   with a different digest is a **conflict** and nothing is written.
   Publication happens only when the ID is absent.
4. A new ID must exceed every retained ID, in any lineage. An ID at or
   below that high-water mark with no retained entry is **retired** and
   can never authorize a publication.
5. A broker that crashes after forwarding an operation leaves the
   resident's result; the operation is not replayed. After a lost reply,
   ask with `receipt ID`; never resend an unknown operation under a new
   ID or in a new lineage.
6. Controller commands that publish without an operation ID (package
   install and activation, settings, `log save`, `timestamps enable`,
   `namespace enable`) are outside this rule. They refuse while a sealed
   draft is pending and report their own outcome; after an unknown
   result, inspect the volume.

*Checked by* `check-guest-native-broker-fs` (lost acknowledgement,
identical and conflicting cold replay, one publication, rollover past 64),
`check-guest-file-capabilities` (replay across broker replacement and
rename), `check-guest-nvme-reset` (a duplicate request after reset does
not write), `check-guest-directory-drafts` and `check-guest-workspaces`.

## 3. Receipt lifecycle

1. **Creation.** At publication the controller appends one 72-byte record
   to `/system/native-fs-receipts`: the ID, the generation it publishes,
   a 32-byte digest of the change, the staging time and the lineage. The
   digest covers the ordered mutations (paths, offsets and bytes) for a
   path-based draft, and the volume, root, object, operation, offset and
   bytes for a capability write, so a renamed path does not change it.
2. **Lookup.** `receipt ID[@LINEAGE]` reports, without writing:

   | Finding | State |
   | --- | --- |
   | Matching record in its lineage | committed, with its generation |
   | Record with another digest | failed (conflict) |
   | Absent, ID above the high-water mark, current lineage | failed |
   | Absent in an older lineage, retired, or ledger unreadable | unknown |
   | Storage unavailable or not yet fenced (`QUERY_REQUIRED`) | unknown |

3. **Fencing.** A receipt is trusted only from a mounted volume that has
   passed the recovery fence (remount, namespace check, service probe).
   A draft, a file target or a workspace checkpoint records the lineage it
   was opened in and cannot publish in another; when the mount detects a
   possibly lost newer generation, the next publication starts a new
   lineage, and bare IDs are then refused in favour of `ID@LINEAGE`.
4. **Retention and GC.** The ledger keeps the newest 64 records. The
   publication that adds the 65th removes the oldest in the same
   generation, so a cut keeps the old ledger whole. Nothing else removes
   a record. Keep a receipt yourself if you need it beyond 64 later
   operations.

*Checked by* `check-guest-native-broker-fs` (rollover, cold refusal of
retired IDs, lineage recovery), `check-native-time-host` (old-lineage
absence stays unknown after damage and a reused ID),
`check-guest-native-time`.

## 4. Scope: what a client can name

1. A client names nothing it was not given. The grants are:
   - plain `eid`: paths under `/work` through the broker, plus explicit
     package access; `/system` is refused;
   - `eid-cap PATH`, `eid-cap-rw PATH`: one file, by object identity;
   - `eid-cap-dir PATH`, `eid-workspace PATH`: one directory, by identity
     and binding;
   - `run --grant ...`: the handles listed in the
     [launch contract](native-launch-contract.md); a stored program never
     names a path, and its path-based storage call is refused.
2. A grant is resolved once, when issued. Renames and aliases never
   retarget it. A file grant goes stale when its object loses its last
   binding; a directory grant when the directory is replaced or moved.
   A stale grant is refused, never silently retargeted.
3. Grants are boot-local and tied to one worker incarnation. They are not
   bearer credentials, cannot be delegated (except a file handle a parent
   passes to a child) and do not survive a reboot. Knowing an object ID
   grants nothing.
4. The receipt ledger is never writable by a client, whatever name it is
   reached by.
5. Paths are absolute and case-sensitive. The filesystem allows 128
   bytes; ring-3 calls carry at most 71.

*Checked by* `check-guest-file-capabilities`, `check-guest-directory-drafts`,
`check-guest-workspaces`, `check-guest-launch`, `check-efs-host`
(identity across rename, alias and remount).

## 5. Concurrency

1. A mount has at most one draft. Every other writer is refused while it
   is open, and while a sealed draft awaits `commit` or `discard` a new
   worker, launch, workspace, package or system publication is refused
   (`worker-draft-pending`). There is no merging and no write-write race.
2. A draft sees its own writes; every other reader sees committed data
   only. `ls`, `find` and grants read the committed namespace.
3. An open reader keeps the bytes it opened. A file lease, a directory
   snapshot or a launch's file handle pins the extents of the generation
   it was opened from; a replacement, rename or re-encoding published
   afterwards is seen only by a new open. The pinned extents are not
   reused until the last reference closes or the mount ends.
4. Re-encoding (`recode`) changes the stored encoding, never the decoded
   bytes or the content ID, and is one publication: a reader of the old
   encoding finishes reading it.
5. A capability offset write patches the object's current bytes at
   publication. It is not a compare-and-swap on the bytes the client saw.
6. Storage runs on the boot processor. On the multiprocessor image a
   stored program on another core reaches storage only through the
   boot processor's handles.

*Checked by* `check-efs-host` (single draft, leases across commits),
`check-guest-package-recode` (old reader across two later generations),
`check-guest-launch`, `check-guest-workspaces`. Rule 6 is checked only
indirectly, by the multiprocessor launch tests.

## 6. Crashes and restarts

| Event | Survives | Lost or ended |
| --- | --- | --- |
| Broker restart or replacement | Every published generation; the receipt ledger; the resident's draft; capability grants held by the resident | The broker's handle epoch: every old session handle is stale, and a client must `fresh` or `resume TOKEN` ([M103](history/eidolonfs-lineage-m103.md#broker-sessions)). A draft opened by the replaced service itself is aborted. |
| NVMe controller reset | Every published generation and receipt | The interrupted command, whose outcome is unknown until `receipt ID`. Storage is refused until the controller is reset, the same volume is found by identity, remounted and fenced, and a new broker passes its probe. A failed step keeps storage offline for the boot. |
| Full reboot or power loss | Published generations, the previous root, pins, receipts, the lineage token, settings, a saved log, a saved workspace checkpoint, a crash dump | Every RAM draft (sealed or not), grant, lease, workspace not saved, launch receipt, replay recording and broker session. An operation interrupted during publication is unknown until `receipt ID`. |
| Damage to the newer root or superblock | The older generation, readable | Possibly the newer generation. A namespace volume mounts read-only (quarantine) until the survivor is accepted; on every volume the next publication starts a new lineage, and absence of a receipt from the old lineage stays unknown. |

*Checked by* `check-guest-native-broker-fs` (draft across replacement,
receipt withheld until the fence), `check-guest-nvme-reset` (early and
late flush loss, refused fence, refused probe, whole-disk comparison),
`check-guest-native-time` (restart before publication),
`check-native-time-host` (damage and quarantine), `check-efs-fuzz`.

## Not promised

- Recovery of a lost generation, or detection of a whole volume restored
  from an older copy or a device that discards acknowledged writes.
- Exactly once for controller commands that carry no operation ID.
- More than one writer, merges, or compare-and-swap.
- Durable or delegable grants.
- Any of this on physical hardware: every test runs on QEMU Q35.
