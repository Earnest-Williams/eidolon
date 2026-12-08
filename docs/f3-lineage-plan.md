# Plan: storage lineage (F3 milestone 3)

Status: implemented in [M103](history/eidolonfs-lineage-m103.md). This is the
final plan, revision 6, 2026-12-01, kept as the record of why.

This plan supersedes the receipt-window fence in #18 (commit d04c584) and
the earlier "receipt epoch" idea. Every statement about the current code
below was checked against the branches named in §8.

## 0. The stack has merged

### State on 2 December 2026

All six PRs below are merged into `main`.

| PR | Merge commit | What shipped |
| --- | --- | --- |
| [#18](https://github.com/Earnest-Williams/eidolon/pull/18) | `c840f35` | M100 receipt times, lifecycle states, kernel log and local console, including the phase 0 stopgap (§4). |
| [#19](https://github.com/Earnest-Williams/eidolon/pull/19) | `7cc4651` | M101 interrupt-driven input, key events, settings, log-first output and crash dumps. |
| [#20](https://github.com/Earnest-Williams/eidolon/pull/20) | `cea0064` | EidolonFS replacement timestamps. |
| [#21](https://github.com/Earnest-Williams/eidolon/pull/21) | `51148c4` | M102 NVMe MSI-X, HPET support, driver-proof crash dumps and frame ownership diagnostics. |
| [#22](https://github.com/Earnest-Williams/eidolon/pull/22) | `52401ca` | No format compatibility commitment until a stable version is declared. |
| [#23](https://github.com/Earnest-Williams/eidolon/pull/23) | `1b4f999` | Skip CI for Markdown-only changes. |

Phase 0 shipped in #18 in place of the receipt-window fence
(`d04c584`). An absent native receipt reports `UNRESOLVED state=unknown`,
including after republishing a surviving tree and rebooting. Absence no
longer tells clients to retry. This is not a replay fence and does not
prevent ID reuse. The combined tree passed all 30 jobs in the
[merged-main workflow](https://github.com/Earnest-Williams/eidolon/actions/runs/46779159247).

**Next: M103 storage lineage (§5), starting from `main`.** The lineage design
is not implemented. §4 records the phase 0 implementation plan; the
references to main and branch state in §§2 and 8 describe the revision 6
review baseline, not the current release. Under #22, readers for older
ledger versions are a convenience for development volumes, not a
compatibility commitment (§3.8).

**Changes from revision 4:**

- **No older builds to protect.** No older build is in use, so there is
  nothing to stay compatible with. The format gating and the
  compatibility tests are dropped. #18 keeps writing ledger version 2 on
  every volume, so receipt times work everywhere. New code still reads
  every older ledger version, because existing volumes and test images
  contain them.

**Changes from revision 3:**

- **Explicit scope binding.** Broker clients bind a scope explicitly:
  they resume with their original scope's token or declare a fresh start,
  and are never attached silently (§3.6).
- **Lineage keys scopes.** Scopes are keyed by lineage, so a lineage
  change starts new scopes by itself. The operator advance (`lane
  advance`, and `:new` for the single-scope fixtures) and the registry
  format change are dropped.
- **Ledger format compatibility.** Revision 4 gated ledger formats and
  added compatibility tests. Revision 5 withdraws that (§3.8).
- **#18's release claim** is exactly "absence no longer tells clients to
  retry".
- **Ledger-wide numbering.** Native ID numbering is ledger-wide and is not
  reset by a lineage change; this is stated and tested.

## 1. Purpose and principle

**The problem.**

- A receipt confirmed `committed` and then lost to a storage rollback must
  never later read `failed`.
- It also must never read `committed` because of a different operation
  that reused its ID.
- Republishing the surviving tree restores a valid filesystem. It proves
  nothing about the lost operation.

**The principle.** An operation's identity is **(lineage, scope, ID)**:

- **Lineage:** one unbroken history of publications on a volume.
- **Scope:** the namespace an ID is unique in.

**Queries.**

- A query names that identity, either explicitly as a token, or through a
  scope the client bound explicitly by its token.
- Nothing is ever bound implicitly after the scope has changed.
- A ledger answers only from a record stored under exactly that identity.
- Anything else asked about an older lineage is `unknown`.

This is F3 milestone 3, "Lineage", in the
[future systems plan](future-systems-plan.md): "accepting a surviving
generation records a new lineage identity; positions from an older lineage
are refused with a resynchronise error."

## 2. Findings that shape the design

1. **Planned already, and "epoch" is taken.** F3 names this lineage. In
   the lifecycle vocabulary an epoch is a broker incarnation (M46, M63,
   M90).

2. **Four receipt ledgers share the hazard.** A lost receipt reads as
   absent in each of them after rollback and republish.

   | Ledger | Code | Built into | Absence today |
   | --- | --- | --- | --- |
   | Native filesystem receipts (M91, M93) | `guest/native_fs_receipt.c`, `/system/native-fs-receipts`, `EIDNFS1` (main), `EIDNFS2` (#18) | Native broker images | `EIDOLON_NATIVE_FS_ABSENT`; `state=failed` from M100 |
   | Lane receipts (M46) | `guest/broker_files.c` with `EIDOLON_BROKER_MULTI`, `/system/broker-receipts-a/-b`, `EIDBFS2`, registry `EIDBNS1` | `guest-broker-multi` (also used by `check-guest-broker-flush` and `check-guest-nvme-reset`), and every native broker image (`build_native_broker` passes `-DEIDOLON_BROKER_MULTI=1`); the M90 journal uses lane A | `B_ABSENT`, Luau `"absent"`. M90 tells clients to resend after absence. |
   | Single-file receipts (M45) | `guest/broker_files.c` without `MULTI`, `/system/broker-file-receipts`, `EIDBFS1` | `guest-broker-files` | `B_ABSENT` |
   | Counter receipts (M44) | `guest/broker.c`, `EIDBRK1`, 24-byte records | `guest-broker` | `B_ABSENT` |

3. **The ledgers have different ID rules.**
   - The native ledger requires strictly increasing IDs. It keeps the 64
     newest records and answers `RETIRED` at or below its high-water
     mark.
   - The broker ledgers only require uniqueness: `(id, namespace)` for
     lanes, `id` otherwise. They never evict; they refuse when full.

4. **Silent rebinding exists today, without any rollback.** M46's
   `:restart` "continues the latest namespace", and `:new` advances it. A
   client that returns after `:new` with only request `7` is attached to
   the new namespace. Its query then answers `absent`, or matches a new
   `7`, although the old outcome was never established. Any scope change
   makes this possible.

5. **Generation numbers repeat across lineages.**
   - `target_object` judges file-capability staleness by
     `r->gen < target->minimum_generation`. After a rollback, the first
     republish reaches the lost generation number again.
   - The version handles used by `shell/eid_dispatch.c` are opened and
     closed inside one dispatch, so they cannot span a remount.
   - The Luau `fs` API never names a generation.

6. **Which drafts outlive a remount.**
   - Mount clears `editing`. An `efs_service` transaction is an EidolonFS
     draft (`es_begin` calls `efs_begin`), so it is unusable after a
     remount.
   - The file-capability draft (`file_draft` in `guest/guest_kernel.c`)
     is resident memory. It survives a remount, and `native_cap_publish`
     publishes it through a fresh `efs_begin`.
   - Remounts inside a session happen through `receipts_ready()` and
     `reopen()` in `guest/broker.c` (M63).

7. **Writers outside the guest kernel.**
   - `tools/efs_recover.c` republishes through
     `efs_namespace_accept_surviving`.
   - `shell/eid.c` and the host tests link `src/efs.c` and
     `src/efs_service.c`.
   - Anything recorded inside `efs_commit` reaches them all.

8. **Entropy timing.**
   - `efs_mount_expected` sets `f->entropy=0`.
   - `gk_bind_storage` rebinds it after every guest mount, and binds none
     unless the source is healthy (`ENT_OK`).
   - So a lineage can only be drawn after mount.

9. **Format mechanics** (verified on #21, the stack tip).
    - Known incompatible features are 1–32.
    - `load()` checks the superblock's feature bits *before* loading the
      tree, and returns `EFS_UNSUPPORTED` for unknown ones.
      `efs_mount_expected` refuses the volume if either slot does.
    - `EFS_FEATURE_LINEAGE=64` and the root-word flag `0x200` are free.
    - The root block is zero from its last field to `CRC_AT` (4092). With
      timestamps, the last field ends at byte 384.
    - The "gained, never lost" mask is `grows`.
    - `tools/inspect_efs.py` validates the root word and the incompatible
      mask independently.

10. **What mount already detects.**
    - `newer_lost` is set when a bank or superblock failed to load and the
      other superblock is not blank.
    - A damaged *older* superblock also sets it. That starts a new lineage
      needlessly, which is conservative.
    - A pin of the lost generation marks the pins damaged and keeps the
      volume read-only.

## 3. Design

### 3.1 Lineage

- **Size and storage.** A lineage is a 128-bit value. Each root records
  `lineage` and `lineage_since`, the generation of the first publication
  in that lineage.
- **The original lineage, `L0`.** It is all zero. A volume without the
  feature bit is in `L0`.
- **New lineages are random.** They are drawn from trusted entropy, and
  zero is never drawn. A counter derived from the surviving root would
  repeat if the first publication of a new lineage were itself lost.
- **Per volume.** A lineage is meaningful only on its volume. The resident
  mounts with an expected identity (`efs_mount_expected` in `reopen()`).

### 3.2 When the lineage changes

| Trigger | Status | Mechanism |
| --- | --- | --- |
| Mount sets `newer_lost` | This PR | The next publication carries a newly drawn lineage. |
| `efs_namespace_accept_surviving`, from the guest or from `efs-recover` | This PR | Same, because it publishes through `efs_commit` while `newer_lost` is set. |
| Restoring a pin, snapshot or backup as current; a boot trial rolling state back | Reserved | Must call the same "begin new lineage" step when built. |
| External rollback: a restored image, or a drive that drops acknowledged writes | Out of scope | Not detectable from the restored image alone (§7). |

A commit cut with no loss detected keeps the lineage.

### 3.3 In-memory lineage state

- **States.** `efs` gains `lineage_state`:
  - `0`: the current lineage is the active root's;
  - `1`: a new lineage is needed but not yet drawn;
  - `2`: drawn, and held in `next_lineage`.
- **Mount** sets state 1 when `newer_lost`, otherwise 0.
- **`efs_lineage()`** draws in state 1. Without trusted entropy it returns
  `EFS_UNSUPPORTED` and stays in state 1.
- **`efs_lineage_current()`** never draws, and in state 1 returns 0 for
  every value.
- **No publication without a draw.** A commit that needs a new lineage and
  cannot draw one fails with `EFS_UNSUPPORTED`. So does anything that must
  record a lineage: a draft, a file target, a fresh scope.
- **Reads need no lineage.** Reads of the current view keep working.

### 3.4 Answering a receipt query

The ledger looks up the record under the query's exact identity. A record
with the same ID under another lineage or scope counts as no record.

| Ledger finding | Scope's lineage is current | Scope's lineage is older (or nothing is current yet) |
| --- | --- | --- |
| Record, same digest | committed | committed: it survived in this history |
| Record, different digest | failed: not this operation | failed: IDs are unique within a lineage and scope, so the surviving record is the operation issued under this identity |
| No record, ID not retired | failed: never committed, may retry | **unknown**: resynchronise, do not resend |
| No record, ID retired (native ledger only, §3.5) | unknown | unknown |
| Ledger unreadable | unknown | unknown |

- **One helper.** `lc_receipt()` in `src/lifecycle.h` implements this
  table.
- **Closed scopes.** A closed scope in the current lineage (one the
  client resumed after `:new` moved its lane on) uses the "current"
  column. No rollback happened, its records are complete, and nothing can
  be added to it any more.

### 3.5 Native filesystem: explicit tokens per request

**Commands.**

- `lineage` gives the current lineage, drawing it if needed.
- `commit ID@L` and `receipt ID@L` name the lineage. `L` is exactly 32 hex
  digits; zero (`L0`) is allowed.
- The native ledger has one scope per lineage, so the lineage is the whole
  scope.

**Bare forms.** A volume "has changed lineage" once the feature bit is set
or a change is pending in this mount.

- **Never changed:** `receipt ID` and `commit ID` act in `L0`, exactly as
  today. No scope change has happened, so nothing can be rebound.
- **Changed:** `receipt ID` and `commit ID` with an explicit ID are
  refused with `EIDOLON_NATIVE_FS_LINEAGE_REQUIRED lineage=<current>`.
- **Automatic `commit`** (no ID) is always allowed. The resident picks a
  fresh ID, so it is never a retry.

**`commit ID@L` with `L` not current.** It never publishes; it answers as
a query:

- the same digest gives `EIDOLON_NATIVE_FS_RECEIPT`;
- a different digest gives `CONFLICT`;
- otherwise it gives `EIDOLON_NATIVE_FS_LINEAGE_STALE lineage=<current>
  state=unknown`.

**Numbering is ledger-wide.**

- Lineage separates identities but does not reset numbering. A new ID
  must exceed the largest ID retained in the ledger, in any lineage.
- Example: the survivor holds `9@L0`, and `10@L0` was lost.
  - In L1, `commit 5@L1` is refused with `LIMIT`.
  - `receipt 5@L1` is retired, so unknown.
  - `commit 10@L1` publishes.
  - `10@L0` stays unknown.
- Rotation never removes the newest record, so the mark never goes down.

**Replies.**

- Every reply about an operation ends with `lineage=<32 hex>`. That is the
  lineage the operation was issued in (its draft's), not necessarily the
  current one.
- New fields go at the end of the line.

### 3.6 Broker clients: explicit scope binding

**Scope identity.**

- **Lanes** (M46, and the journal in native images): the scope is
  `(lineage, namespace)`.
  - A lane's current scope is the current lineage with the registry's
    namespace.
  - A lineage change gives every lane a new current scope without
    touching the registry.
  - `:new` still advances the namespace inside the current lineage, as
    today.
- **Single-scope fixtures** (M44 counter, M45 single file): the scope is
  the lineage.
- **Records** store their lineage; lane records keep their namespace. The
  key is `(lineage, namespace, id)` or `(lineage, id)`.

**Scope tokens.**

- Lanes: `<lineage, 32 hex>.<namespace, 16 hex>`.
- Single-scope fixtures: `<lineage, 32 hex>`.
- A token is interpreted within the caller's lane, which comes from the
  task and never from the request. A client can only name scopes of its
  own lane.

**Handshake (required).** A session starts unbound. Every query or append
before a handshake returns `B_REFUSED`.

- **`fresh`.** Binds the session to the lane's current scope and returns
  its token. The client thereby declares it has no outstanding operations
  from any earlier scope. Refused if no lineage can be drawn.
- **`resume TOKEN`.**
  - If `TOKEN` is the lane's current scope, the session binds fully.
  - Otherwise it binds query-only:
    - queries follow §3.4;
    - appends never write. An append that matches a record returns its
      original result. Any other append returns the new code `B_RESYNC`:
      the outcome is unknown, do not resend, start fresh to write.
  - A token for a scope that never existed, or was lost, finds no records.
    It answers `resync` (older lineage) or `absent` (current lineage,
    closed namespace).
- **`scope`.** Returns the bound token, or none.

**Recovery and fresh starts.**

- **Recovery is precise.** A returning client resumes with its token and
  gets answers from its own scope, whatever has happened since: a
  rollback, `:new`, or both.
- **A fresh start refuses old retries.** Its IDs are interpreted in the
  new scope, which by its own declaration is where all its operations
  live.

**Remount inside a session.**

- If a remount changes the lineage, a fully bound session becomes
  query-only, since its scope is no longer current. Appends return
  `B_RESYNC` until the client binds fresh.
- Broker handles go stale through the existing epoch advance.

**Deliberate changes from M46.**

- `:restart` no longer attaches a client to the latest namespace; the
  client must handshake.
- A client holding an old token can query its own lane's old scope,
  read-only. M46 said old receipts are "no longer visible to that task";
  recovery needs them visible to the client that owns them.

**Interfaces.**

- **Broker wire** (`guest/broker.h`): `B_FRESH`, `B_RESUME` and `B_SCOPE`
  are appended to the operation enum, with the token carried in the
  message's 160-byte `data`. `B_RESYNC` is appended to the status enum.
- **Journal** (`shell/eid_ipc.h`): `EI_JOURNAL_FRESH`, `EI_JOURNAL_RESUME`,
  `EI_JOURNAL_SCOPE` and `EJ_RESYNC` are appended the same way.
- **Fixture client** (`guest/broker_user.c`): `fresh`, `resume TOKEN` and
  `scope` commands, and the `resync` status.
- **Luau** (`guest/native_luau.cpp`):
  - `journal.fresh()` returns a status and a token;
  - `journal.resume(token)` returns a status;
  - `journal.scope()` returns the token, or nil;
  - `"resync"` joins the status table.

### 3.7 Drafts, targets and handles

**Drafts** record the lineage current when they are **opened**, using
`efs_lineage()`; opening is refused if no lineage can be drawn.

- An `efs_service` transaction records it at `es_begin`.
- The file-capability draft records it at its first write.
- Sealing keeps that lineage.
- Each later use checks it:
  - `es_*` operations and `es_publish` return `ES_STALE`;
  - `native_fs_commit` and `native_cap_publish` refuse with
    `EIDOLON_NATIVE_FS_LINEAGE_STALE` and discard the draft through the
    existing `revoke()` path.

**File targets.**

- `efs_target` stores the lineage at grant time, and `target_object`
  returns `EFS_STALE` unless it is current.
- `efs_target_file` takes a `const efs *` and cannot draw, so it returns
  `EFS_UNSUPPORTED` in state 1. The grant path calls `efs_lineage()`
  first.

**Broker handles.** No change: the epoch advance after `reopen()` already
makes them stale.

### 3.8 Formats

- **No compatibility commitments.** No version constrains a later one
  until Earnest declares a stable point. This is the project policy in
  `docs/current-verification.md` (PR #22). Formats here may change again
  without migration.
- **The volume.** `EFS_FEATURE_LINEAGE` is set by the first publication of
  a new lineage. The bit is how the root parser knows the lineage fields
  are present.
- **Ledgers.**
  - New code reads every older version. This is a convenience for
    existing development volumes and test images, not a commitment, and
    can be dropped.
  - Its next write rewrites the ledger in the new version.
  - Records from older versions read as lineage `L0`.

### 3.9 Unchanged

- Generation numbering, commit ordering, pins, quarantine and its lifting.
- Automatic numbering (`highest + 1`).
- Broker epochs, and the namespace registry format (`EIDBNS1`).
- The Luau `fs` API.

## 4. Phase 0, on #18: stopgap

**Release claim, exactly:** "absence no longer tells clients to retry".

- This is not a replay fence.
- After a rollback an ID can be reused. The old query can then get a false
  `committed` (identical bytes) or a false `failed` (a conflict).
- The docs and the register claim say so.

**Steps.**

1. **Revert d04c584** with `git revert`. This keeps `newer_lost` and
   `efs_view_may_be_rolled_back`, which come from the earlier #18 commit.

2. **Make absence non-retryable for native receipts**, on every volume.
   - `nf_receipt_state(unsigned rc)`: `OK` is committed, `CONFLICT` is
     failed, and everything else is unknown. Drop the `rolled_back`
     argument.
   - `guest/guest_kernel.c`: `receipt ID` that finds no receipt replies
     `EIDOLON_NATIVE_FS_UNRESOLVED id=… state=unknown`, not
     `EIDOLON_NATIVE_FS_ABSENT`.
   - `commit ID` with a sealed draft and no receipt still publishes.

3. **Host tests** (`tests/check_lifecycle.c`).
   - **`operations()`:** the pre-commit assertion and the post-restart
     outcome become "committed or unknown". Committed still happens
     exactly when the generation advanced. The summary line becomes
     `(… committed, … unknown)`.
   - **`rolled_back()`:** the missing receipt is unknown after rollback,
     after a restart, after republish, and after a further restart.
   - **Summary line:** `Lifecycle receipts: a missing receipt is unknown
     before and after republish and reboot PASS`. The
     `host-lifecycle-rollback` expectation is updated to match.

4. **Guest tests.**
   - Expect `UNRESOLVED` and `state=unknown` in
     `tools/check_guest_native_broker_fs.py` (`receipt 73`),
     `tools/check_guest_file_capabilities.py` (both `receipt 1` cases) and
     `tools/check_guest_native_time.py` (`receipt 7`).
   - Revert d04c584's offset changes in these tools and in
     `tools/check_guest_native_write_protection.py`.

5. **Docs on #18.**
   - **`docs/time-logs-console-m100.md`, the M91 note and the register
     claim:**
     - the exact release claim;
     - the reply change;
     - lost-acknowledgement recovery: `committed` settles it, and
       `unknown` means do not resend under that ID;
     - the reuse limitation.
   - **`docs/lifecycle-states.md` and the M46 and M90 notes:**
     - after a storage rollback, `absent` from a lane or the journal can
       be wrong, and this stays unresolved until lineage lands;
     - M46's `:restart` after `:new` attaches a returning client to the
       new namespace, with the same consequence;
     - M90's advice to resend gets this caveat.

6. **Land.**
   - Run the full gate.
   - Restack #19 and #21 with `git rebase --onto <new #18> d04c584`. The
     only expected conflict is the `host-lifecycle-rollback` line in
     `docs/release-register.json`.
   - Push with lease, confirm CI, and comment on #18 with the claim and
     its limits.

## 5. The lineage PR ("M103: storage lineage", on the stack tip)

Commits follow the phases, in order. Each step ends with its completion
check.

### Phase 1: EidolonFS (`src/efs.h`, `src/efs.c`)

1. **Format.**
   - Add `EFS_FEATURE_LINEAGE=64` to the enum, to the known mask in
     `load()`, and to `grows`.
   - Add `ROOT_LINEAGE=0x200`, accepted by the root-word check in
     `load_tree`.
   - Fixed offsets for every namespace mode: `LINEAGE_AT=384` (16 bytes)
     and `LINEAGE_SINCE_AT=400` (8 bytes). With the flag, the zero-tail
     starts at 408.
   - With lineage but no timestamps, bytes 376–383 must be zero. Every
     byte from `identity_tail` to `CRC_AT` that is not a present field
     must be zero.
   - `efs_root` gains `uint8_t lineage[16]; uint64_t lineage_since;`.
   - `store_tree` writes the flag and fields when
     `incompat & EFS_FEATURE_LINEAGE`. `load` requires the flag to match
     the bit.
   - With the bit: the lineage is nonzero and `1 <= lineage_since <= gen`.
     Without it, both are zero.

   Done when old images mount unchanged and a root with the bit
   round-trips.

2. **Cross-bank checks**, when both banks are valid:
   - the bit may be gained but never lost (via `grows`);
   - equal lineages need equal `lineage_since`;
   - different lineages need `newer.lineage_since == newer.gen`.

   `same_generation()` also compares the lineage fields. `load_pins` and
   `namespace_agrees` must accept older pinned roots without the bit.

3. **State, drawing and publication.**
   - Add the §3.3 state machine and a static `lineage_draw()` that refuses
     zero.
   - In `efs_commit`, before `move(&f->pending,&f->overlay,…)`: if the
     state is not 0, draw (or return its error). Then set
     `pending.lineage`, `pending.lineage_since=pending.gen` (after the
     increment), and `pending.incompat|=EFS_FEATURE_LINEAGE`. Otherwise
     copy the active root's fields.
   - After publication the state returns to 0. An untouched commit changes
     nothing.

4. **API**, next to `efs_view_may_be_rolled_back`:
   ```c
   efs_rc efs_lineage(efs *, uint8_t out[16], uint64_t *since); /* draws; EFS_UNSUPPORTED without entropy */
   int efs_lineage_current(const efs *, const uint8_t lineage[16]); /* never draws; 0 in state 1 */
   int efs_lineage_changed(const efs *); /* bit set, or state != 0 */
   ```

5. **File targets.**
   - Add `uint8_t lineage[16]` to `efs_target`.
   - `efs_target_file` returns `EFS_UNSUPPORTED` in state 1.
   - `target_object` adds the `efs_lineage_current` test.
   - The grant code in `guest/guest_kernel.c` calls `efs_lineage()`
     first.

### Phase 2: The shared rule (`src/lifecycle.h`)

6. **Add `lc_receipt()`.**
   ```c
   enum lc_receipt { LC_RECEIPT_PRESENT, LC_RECEIPT_CONFLICT, LC_RECEIPT_ABSENT,
                     LC_RECEIPT_RETIRED, LC_RECEIPT_UNREADABLE };
   static inline enum lc_operation lc_receipt(enum lc_receipt r, int lineage_current);
   ```
   It implements §3.4. `nf_receipt_state()` becomes an adapter over it,
   replacing phase 0's blanket "unknown".

### Phase 3: Native filesystem (`guest/native_fs_receipt.c/.h`, `guest/guest_kernel.c`)

7. **Ledger version 3.**
   - Tag `EIDNFS3`, with an 8-byte header.
   - 72-byte records: `id, generation, digest[32], time, lineage[16]`.
     Lineage goes last, so existing offsets don't move.
   - Capacity stays 64, so the ledger is at most 4,616 bytes. Size
     `table` and `raw` for that.
   - Reads v1, v2 and v3; v1 and v2 records are `L0`. Writes are always
     v3 (§3.8).
   - Validation: generations strictly increase, and IDs strictly increase
     over all records.
   - `nf_receipt(fs, lineage, id, digest, &gen, &highest, &time)` returns
     `OK` or `CONFLICT` for the exact key. With no record for the key, it
     returns `RETIRED` if `id <= highest`, otherwise `ABSENT`.
   - `nf_receipt_stage(fs, lineage, id, digest, time)` returns the new
     code `NF_RECEIPT_STALE` unless the lineage is current. It requires
     `id > highest`, the ledger-wide mark (§3.5).

8. **Commands and replies.**
   - Implement §3.5.
   - `lineage` replies `EIDOLON_NATIVE_FS_LINEAGE lineage=<32 hex>
     since=<hex>`, with `since=0` meaning not yet published. If no lineage
     can be drawn, it replies `EIDOLON_NATIVE_FS_LINEAGE_UNAVAILABLE`.
   - Extend `request_id` by hand, with no regex: decimal digits, then
     optionally `@` and exactly 32 hex digits. Anything else replies
     `EIDOLON_NATIVE_FS_LINEAGE_INVALID`.
   - An answer §3.4 calls failed replies `EIDOLON_NATIVE_FS_ABSENT …
     state=failed`. Unknown answers keep `UNRESOLVED`.

9. **Drafts.** Bind the `efs_service` transaction (`src/efs_service.c`)
   and `file_draft` as §3.7 describes.

### Phase 4: Broker ledgers and sessions (`guest/broker_files.c/.h`, `guest/broker.c/.h`, `guest/broker_user.c`, `shell/eid_ipc.h`, `guest/native_luau.cpp`, `guest/guest_kernel.c`)

10. **Formats.** Lineage goes last in each record. Older versions are
    read, and the next write uses the new version (§3.8).

    | Ledger | Old | New |
    | --- | --- | --- |
    | Lane receipts | `EIDBFS2`, 56-byte records | `EIDBFS4`, 72-byte records |
    | Single-file receipts | `EIDBFS1`, 48-byte records | `EIDBFS3`, 64-byte records |
    | Counter receipts | `EIDBRK1`, 24-byte records | `EIDBRK2`, 40-byte records |

    - Size the `ledger` buffers for the new widths.
    - Uniqueness becomes `(lineage, id, namespace)` for lanes and
      `(lineage, id)` otherwise.
    - The registry (`EIDBNS1`) is unchanged.

11. **Status codes and operations.**
    - Append the §3.6 codes and operations to their enums, so existing
      values keep their numbers.
    - Extend the `_Static_assert` in `guest/guest_kernel.c` to include
      `EJ_RESYNC == B_RESYNC`.
    - Add `"resync"` to the Luau status table. Unknown codes already map
      to `"storage"` there.

12. **Sessions.**
    - Each lane session holds `bound`, `token` and `writable`. They are
      cleared by `client_start` and when the task ends.
    - Implement the §3.6 handshake and the remount rule.
    - `receipts_ready()` keeps its check that the namespace numbers are
      unchanged.

### Phase 5: Host programs and tools

13. **Bind entropy wherever a loss can be followed by a publication.**
    - `tools/efs_recover.c` binds host entropy (`getrandom`) with
      `efs_set_entropy`, prints the new lineage, and refuses clearly
      without entropy.
    - `shell/eid.c` binds host entropy the same way.
    - The host tests bind it where they publish after a loss:
      `tests/check_efs.c`, `tests/check_efs_worker.c`,
      `tests/check_pins.c`, `tests/check_lifecycle.c` and
      `tests/check_efs_crash.c` (from #19).
    - Run each. Any loss-path case that now fails with `EFS_UNSUPPORTED`
      needs the binding.

14. **Python tools learn the bit, flag and fields**, and report the
    lineage without ever setting it:
    - `tools/inspect_efs.py`, which the guest tools use through
      `check_guest_packages.current`;
    - `tools/mkefs.py`;
    - `tools/check_efs.py`, `tools/check_bootfs.py`, `tools/check_tune.py`
      and `tools/check_guest_package_health.py`.

    The bootfs build (`-DEIDOLON_BOOTFS`) gains the parser from
    `src/efs.c`.

### Phase 6: Tests

15. **First acceptance test: same ID, same bytes, two lineages**
    (`tests/check_lifecycle.c`).
    - Commit `5@L0` with bytes B, and confirm committed.
    - Damage the newest bank and restart. Confirm `5@L0` is unknown.
    - Commit `5@L1` with bytes B.
    - Confirm `5@L0` is still unknown and `5@L1` is committed, right after
      the commit and after each of two restarts.
    - Run this through each republish path: a receipted commit, an
      unrelated scoped commit, and accept-surviving.
    - Mutation check: a build whose lookup ignores lineage must fail it.

16. **Native numbering**, with a surviving higher ID (§3.5).
    - The survivor holds `9@L0`, and `10@L0` is lost.
    - `5@L1` is refused, and `receipt 5@L1` is unknown.
    - `10@L1` publishes, and `10@L0` stays unknown.

17. **Broker scopes.** Each case runs on the host first, with the broker
    ledger logic linked into `check_lifecycle`, then on QEMU.
    - **Reconnect after the operator advances the lane** (M46 fixture):
      1. Client A starts `fresh` and gets token T. It appends 7.
      2. `:new` A, then `:restart` A.
      3. `query 7` without a handshake is refused.
      4. `resume T`: `query 7` is `ok`, `query 8` is `absent`, and `append
         9` is `resync`.
      5. `fresh` gives T2: `query 7` is `absent`, and `append 7`
         publishes.
      6. `resume T` again: `query 7` still returns its original result.
    - **Reconnect after a rollback:**
      1. `fresh` gives `T=(L0,N)`. Append 7 with bytes B.
      2. Damage the newest bank and reboot.
      3. `resume T`: `query 7` is `resync`, and `append 7` is `resync`.
      4. `fresh` gives `(L1,N)`. `append 7` with bytes B publishes.
      5. `resume T`: `query 7` is still `resync`.
    - **Both:** a rollback followed by `:new`, resuming each of the three
      tokens.
    - **Remount inside a session that changes lineage:** the bound session
      becomes query-only.
    - **Lane isolation:** lane B presenting A's token sees only B's
      records.
    - **Journal:** the same with `journal.fresh()`, `journal.resume()` and
      `journal.query()`; a call before the handshake is `refused`.
    - **Single-scope fixtures:** the rollback case with scope tokens.

18. **The rest of `tests/check_lifecycle.c` and `tests/check_efs.c`.**
    - **Answer rules:**
      - every cell of §3.4;
      - bare `receipt ID` and `commit ID` are refused after a change,
        while automatic `commit` works;
      - `commit ID@Lold` never publishes;
      - v1 and v2 ledgers read as `L0`;
      - `operations()` goes back to committed-or-failed in `L0`.
    - **Drafts:** a draft opened before a lineage change is refused, even
      when sealed after it.
    - **Lineage lifecycle:**
      - a fresh volume is `L0` with no bit, and a clean restart keeps it
        that way;
      - after a loss and a publication, the bit and `lineage_since`
        survive a restart;
      - a restart while a change is pending draws a different lineage;
      - if the first publication of a new lineage is lost, a third,
        distinct lineage is drawn;
      - accept-surviving carries a new lineage.
    - **Without entropy:** commit, `es_begin`, `fresh` and grants are
      refused, reads still work, and `efs_lineage_current` is false for
      every value.
    - **Parser:** it rejects a nonzero lineage without the bit, the flag
      without the bit, and a newer bank that has lost the bit.
    - **Older state:** an L0 pin stays readable, and a file target is
      stale after loss and republish.

19. **Guest tests**, at both sector sizes. Damage is done in the disk file
    between boots, with the bank located by `tools/inspect_efs.py`.
    - **Native filesystem:** a new `tools/check_guest_lineage.py` runs:
      - the tokens and bare forms of §3.5;
      - acceptance test 15;
      - numbering test 16;
      - a capability draft opened before a forced lineage change.
    - **Broker scopes:** the step 17 cases run in
      `tools/check_guest_broker_multi.py`,
      `tools/check_guest_native_journal.py`,
      `tools/check_guest_broker_files.py` and
      `tools/check_guest_broker.py`. Every existing session in those tools
      gains a handshake.
    - **`check_guest_broker_flush.py` and `check_guest_nvme_reset.py`**
      gain only the handshake; their outcomes are unchanged.

20. **Release register.**
    - Add the M103 claim and checks.
    - Update `host-lifecycle-rollback`, and confirm
      `host-lifecycle-operations` still matches.
    - Every expectation ends in `PASS`.

### Phase 7: Documentation

21. **New `docs/eidolonfs-lineage-m103.md`:** format, triggers, state
    machine, the answer rule, numbering, tokens, the handshake, drafts,
    formats, entropy, tools and limits.
22. **`docs/lifecycle-states.md`:** §3.4 becomes the receipts row; add
    rows for lanes, the journal, the fixtures, file targets and drafts;
    mark milestone 3 delivered.
23. **`docs/future-systems-plan.md`:** mark F3 milestone 3 delivered.
    Indexed metadata, sandbox images and the agent interface record
    `(lineage, generation)` and use tokens.
24. **Earlier notes:** the M44, M45, M46, M90 and M91 notes and
    `docs/time-logs-console-m100.md` get the new replies, commands and
    handshake; remove the phase 0 caveats.
25. **Project status pages:** `docs/current-storage.md`,
    `docs/current-roadmap.md`, `docs/current-verification.md` and
    `PROJECT-STATUS.md`.

### Phase 8: Landing

26. **Gate, push, report.** Run the full local gate on the PR head, push,
    wait for CI to pass, and report. Do not merge without being asked.

## 6. Decisions (all settled)

1. **Lineage size:** 128-bit, random.
2. **Native bare forms after a change:** `receipt ID` is refused, and so
   is `commit ID` with an explicit ID. Automatic `commit` is allowed.
3. **Entropy:** nothing publishes or records a lineage without trusted
   entropy. Reads still work.
4. **External image rollback:** out of scope, and documented.
5. **Broker scopes:** bound only by an explicit handshake (`fresh` or
   `resume TOKEN`), never implicitly. This replaces revision 3's operator
   advance.
6. **M44 and M45 fixtures:** included, with the lineage as their scope.
7. **Ledger formats:** no older builds are in use, so new code reads
   every older version and writes the newest. #18 writes version 2 on
   every volume.

## 7. Limits and costs

- **External rollback.** A restored image, or a drive that drops
  acknowledged writes, leaves a self-consistent volume with the old
  lineage. Nothing on the volume can reveal it.
- **The #18 stopgap is not a replay fence.** Until this PR lands, reuse
  of a lost ID can produce a false `committed` or a false `failed` for the
  old query.
- **Ledgers grow past one block.** In version 3, staging a receipt takes
  one more draft page (of 64). A worker draft at the old
  maximum is refused cleanly with `LIMIT`.
- **Some lineage changes are needless.** A damaged older superblock also
  starts a new lineage.
- **Tokens are per volume.** A different volume that carries the same
  identity is an external replacement.
- **M46's visibility rule changes.** A client holding a token for its own
  lane's old scope can read that scope.

## 8. Verified against

| Statement | Where checked |
| --- | --- |
| Feature bits 1–32 are used; unknown bits are refused before the tree loads; either slot being unsupported refuses the mount; `0x200` and 64 are free; the `grows` mask | `src/efs.c` and `src/efs.h` on `wave1/nvme-hpet-crash` (#21): `load()`, `load_tree`, `efs_mount_expected` |
| Root layout and offsets | `src/efs.c` (`load_tree`, `store_tree`), `src/efs.h` |
| `newer_lost` conditions; a pin of the lost generation keeps the volume read-only | `efs_mount_expected`, `load_pins` |
| Entropy is cleared at mount and rebound by `gk_bind_storage` | `src/efs.c`, `guest/guest_kernel.c`, `guest/broker.c` (`reopen()`) |
| `es_begin` calls `efs_begin`; version handles live within one dispatch | `src/efs_service.c`, `shell/eid_dispatch.c` |
| `file_draft` lives in the resident; `native_cap_publish` | `guest/guest_kernel.c` |
| Ledger formats, record widths, uniqueness and ID rules; main reads only `EIDNFS1` | `guest/native_fs_receipt.c` (main and #18), `guest/broker_files.c`, `guest/broker.c` |
| `:restart` continues the latest namespace and `:new` advances it; the supervisor is excluded by `EIDOLON_BROKER_SERVICE_ONLY` | `guest/broker.c`, `docs/multi-client-file-broker-m46.md`, `Makefile` |
| Operation and status enums; the 160-byte message `data`; the Luau status table | `guest/broker.h`, `shell/eid_ipc.h`, `guest/native_luau.cpp` |
| Which image each broker test uses; which programs link `src/efs.c` | `Makefile` |
| Tests that expect `ABSENT` or `absent` | `tools/check_guest_*.py`, `tools/mkefs.py` |