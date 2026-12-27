# Lifecycle states (F3 vocabulary)

[Project status](../PROJECT-STATUS.md) · [Future systems plan, F3](future-systems-plan.md#f3-lifecycle-and-continuity-m)

Eidolon already handles things that disappear, get replaced or come back,
but each mechanism grew its own words:
- broker epochs;
- reader leases that go stale;
- receipts that settle uncertain commits;
- the recovery quarantine.

This note fixes one vocabulary for all of them, so that later systems (the
agent interface, devices, networking, queries, snapshots) report the same
states the same way. It is milestone 1 of F3, plus the first conformance
tests and the first user-visible report, delivered with
[M100](history/time-logs-console-m100.md).

It is a vocabulary, not a framework. Subsystems keep their own mechanisms
and map their outcomes onto these states where they report to a person or
to another subsystem. The normative mappings live in `src/lifecycle.h`,
with the receipt mapping in `guest/native_fs_receipt.h`.

## States

| Entity | State | Meaning |
| --- | --- | --- |
| Binding (a name) | **bound** | The name reaches an object in the view. |
| | **dangling** | The name reaches nothing; its object may still exist under another name. |
| Capability (held authority) | **valid** | Usable now. |
| | **revoked** | Withdrawn by its issuer; not coming back. |
| | **stale** | Issued under an epoch, mount, generation or binding that has ended. Only a durable grant can issue a new one. A stale capability is never silently retargeted. |
| Service or device | **available** | Serving normally. |
| | **unavailable** | Not serving now, and may return. Callers get an error at a defined point, never a hang. |
| | **restarting** | Serving in a reduced or recovering mode until an explicit step completes. |
| | **gone** | Will not return. |
| Operation (durable outcome) | **pending** | Staged, not yet submitted for publication. |
| | **committed** | Durably applied. |
| | **failed** | Not applied, and safe to retry. |
| | **unknown** | May or may not have been applied. It is resolved by receipt, never by guessing. A non-idempotent operation is not retried while unknown. |

## Transitions

- **Binding:** bound becomes dangling when the name is unlinked or renamed
  away; dangling becomes bound when a name is created or renamed in.
- **Capability:**
  - valid becomes stale when its basis ends: a remount for a lease, a
    service rebind (broker replacement) for a session handle, an unbound
    object for a file target, a retired generation for a version.
  - valid becomes revoked by an explicit refusal (`EFS_DENIED`).
  - Neither stale nor revoked returns to valid. A new capability is
    issued instead.
- **Service:**
  - available becomes unavailable when a commit fails after writing, and
    the mount then demands a restart;
  - unavailable becomes available after a successful remount;
  - a namespace volume with a damaged newer bank mounts restarting
    (quarantined read-only);
  - restarting becomes available only by accepting the survivor. Another
    restart does not lift it.
- **Operation:**
  - pending becomes committed or failed when publication completes or is
    refused before any write;
  - pending becomes unknown when publication fails after writing;
  - unknown becomes committed or failed by receipt;
  - an unknown operation whose receipt has been retired stays unknown.

## Mapping onto existing mechanisms

| Mechanism | Entity | Mapping |
| --- | --- | --- |
| EidolonFS path lookup | Binding | `EFS_OK` is bound; `EFS_MISSING` is dangling. Other errors say nothing about the binding. |
| Reader lease (`efs_lease_*`) | Capability | `EFS_STALE` after a remount or a close. |
| File target (`efs_target_*`, file capabilities) | Capability | Valid across renames and aliases; `EFS_STALE` once unbound, on another volume or root, or rolled back. |
| Retained version read | Capability | `EFS_STALE` once the generation is no longer retained. |
| Service handles and broker epochs (M90) | Capability | Rebinding the service (a broker replacement) or disconnecting a session makes every handle `ES_STALE`; the codes match EidolonFS's. |
| Mount state | Service | Ready is available; not ready (a failed commit or no mount) is unavailable; recovery quarantine is restarting. |
| `efs_commit` | Operation | `EFS_OK` is committed. A failure that leaves `must_remount` is unknown. Any other failure is failed. |
| Native receipts | Operation | A matching receipt in its issuing lineage is committed; a conflicting digest is failed. A current-lineage absence is failed; older-lineage absence, retirement and unreadable ledgers are unknown. |
| Broker lanes, journal, and single-scope fixtures | Operation | A session binds explicitly. Matching receipts in an old scope can be read; a missing older-lineage receipt or unmatched append to an earlier scope returns resync. |
| Drafts and file targets | Capability | Binding to the opening lineage prevents a stale publication even if the same generation or ID is seen again. |

## Rules

These are carried over from the plan:

- **Unavailability is explicit.** It is reported as an event or an error at
  a defined point, never as a hang.
- **Unknown is resolved by receipt, never by guessing.**
- **Nothing restored assumes continuity.** After a restore or recovery,
  names are re-resolved, capabilities revalidated and devices reconnected.
- **Lost history starts a new lineage** ([M103](history/eidolonfs-lineage-m103.md)).
  When a surviving generation is accepted, positions in the old history
  must resynchronise.

## What reports these states today

- **Receipt queries:** the native controller's `receipt ID@TOKEN` and
  `commit ID@TOKEN` replies include `state=` (committed, failed or unknown), and
  `time=` when a receipt is present.
- **Conformance tests:** `tests/check_lifecycle.c`, run by
  `check-native-time-host`, drives supported storage transitions across
  simulated restart and service replacement:
  - bindings across rename and restart;
  - leases, file targets, versions, service epochs and disconnects going
    stale;
  - replacement aborts its own live draft and revokes its sessions,
    but leaves a resident draft opened while the service was idle or after
    remount intact. On the same mount, the resident must end an active
    service writer through the service before opening another draft;
  - a volume going unavailable after a failed commit and restarting under
    quarantine until the survivor is accepted;
  - a receipted commit cut at every write and flush, under both a lost and
    a durable-but-failed flush. Every cut reports unknown, and after a
    restart the receipt alone decides committed or failed, always in
    agreement with the published generation;
  - a receipted commit whose newest tree is then damaged: mount falls
    back, and the missing old-lineage receipt stays unknown after a new
    publication and cold reboot, even if the same ID and bytes are reused;
  - an unpublished draft and its staged receipt vanish on restart; retired
    and unreadable ledger entries stay unknown instead of allowing a retry.
- **Q35 restart check:** the native console stages and seals a draft, then
  the test stops the VM before publication. A fresh VM on the same image
  cannot publish that draft. A new approved draft publishes and its
  receipt and bytes survive another restart. Both NVMe sector sizes run
  this check in the `native-time` gate.

## Not done

- **Milestone 2 (conformance) is partial.** Only receipts report through
  the common names to a person. Devices, the broker's own status lines and
  Luau errors still use their local words.

- **Connections, jobs and graphs** have no states here yet. The
  [live connections background](workspace-graph-plan.md#connection-lifecycle-and-neighbouring-graphs)
  needs a peer to see *suspended*, *resumed*, *exhausted*, *revoked*,
  *ended* and *unreachable*, even while its data is blocked. The
  connection contract
  ([section 15](future-systems-plan.md#15-live-connections-panes-and-desktops-l),
  milestone 1) maps these onto this vocabulary, adding a state only where
  none fits. *Suspended* is the likely addition: unlike *unavailable*, it
  is deliberate and has an expiry.

- **Tools and organs** from the backlog are not yet lifecycle classes.
