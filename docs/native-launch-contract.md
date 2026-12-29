# M107: a stored program runs under an explicit start-up contract

[M106](native-static-elf-inspection.md) checked the layout of one committed
EidolonFS file. This milestone loads that file and runs it, so every
decision the launch needs is settled here once instead of at each call site.

## The contract

**Only the controller launches.** `run` exists in the resident command
table, next to `elf check`. No worker holds a launch request: the native ABI
has no operation that starts a program, and a launched program receives no
path, no namespace and no way to name another file. Spawning stays separate
work.

**A program gets exactly six words of start-up state.** At entry `rsp` and
`RDI` name one `gu_startup` record on the program's own stack:

| Field | Meaning |
| --- | --- |
| `version` | `1`; any other value is a refusal in the program, not a fallback |
| `argc`, `argv` | bounded argument count and the address of `argc` pointers, `argv[argc]` zero |
| `time_ms` | wall time this launch may run, enforced by the resident; positive, or 0 for a resident launch (below) |
| `memory_bytes` | anonymous memory this launch may reserve at once; a map past it fails and the program continues |
| `caps`, `ncaps` | address of a `gu_cap` table; each entry is `{kind, handle}` |

There is no environment block, no auxiliary vector, no interpreter and no
path. Registers are otherwise the zeroed frame the native loader already
establishes.

**Handles, not paths.** The capability kinds are console output, console
input (including key events), the monotonic and wall clock, conditioned entropy,
read access to one file, read access to one directory, and a proposed
edit to one file (both below). A file handle is a resident object binding resolved
once at grant time; `GU_CAP_READ` serves bytes from it and never resolves a name.
It reports success and the byte count separately, so a read at the end of the
file succeeds with zero bytes instead of looking like a refusal.
The pathname in `argv[0]` is an inert label, not a namespace grant.

A file grant reads the committed version pinned at launch. Opening a new
file at the old name or replacing the existing object cannot change the grant's
bytes. Each file and the executable hold a separate boot-local lease. The
filesystem retains their extents across publications until the last reference
closes or the mount is invalidated. A directory working copy snapshot can be
retained at the same time. A `GU_SERVICE` request, the path-based storage call embedded images
use, remains refused for a launched program because a path is not authority.

### Read-only directory grants

`run --grant dir:/work/PATH` gives the program one directory handle
(`GU_CAP_DIR_READ`). The grant is resolved once, at launch, to the
directory's stable identity and its binding, as the controller's Luau
directory grants are (M104). Every use rechecks both: if the directory is
replaced or moved, the grant reaches nothing more, and the call is refused
with `capability=stale-directory`. A launch holds at most one directory
grant, under `/work/`, on a volume with stable identities.

- `GU_DIR_ENTRY` lists the entries directly inside the granted directory,
  or inside a subdirectory named by a relative path, one index at a time:
  name, file or directory, size, and the generation the entry was read
  from. Entries come in path order. A listing that sees the generation
  change part-way should start again.
- `GU_DIR_OPEN` opens a file at a relative path beneath the grant and
  returns a new file handle for `GU_CAP_READ`. The file is pinned when it
  is opened: a replacement published afterwards is seen only by a new open.
  A file with a second binding is refused, because the alias could name
  the same object from outside the grant. At most four such files are held
  at once.
- `GU_CAP_CLOSE` releases a file handle. Handles are never reused within a
  launch.
- A relative path is canonical: no `.`, `..` or empty component, no
  leading `/`, printable ASCII only. Name resolution never adds authority,
  as in the [namespace design](eidolonfs-namespace-design.md).
- The grant is read-only. A child cannot be given the directory itself; a
  parent may pass on a file it opened through the grant, like any other
  file handle. On the multiprocessor console, `revoke JOB HANDLE` with the
  directory's handle revokes the directory and every file opened through
  it, wherever those files were passed.

The native SDK wraps these as `en_dir_entry`, `en_dir_open` and
`en_cap_close`.

### Write grants: a proposal, not a publication

`run --grant write:/work/FILE` gives the program a write handle
(`GU_CAP_FILE_WRITE`) for one existing, singly bound file, resolved at
launch by identity. The program cannot publish anything. `GU_CAP_WRITE`
transfers at most 4 KiB per call, either the whole new contents
or bytes at an offset, in the same draft a Luau capability session uses.
A later non-append write replaces the staged edit. The file's published bytes do not
change while the program runs.

- **At a normal exit** (any status) the edit is sealed with its digest and
  offered: `EIDOLON_LAUNCH_DRAFT op=replace|write-at bytes=N`, then the
  usual draft-ready line. The controller decides with `commit` (with an
  operation ID and a receipt, as for any draft) or `discard`. Until then a
  new launch is refused with `worker-draft-pending`.
- **Any other end** (fault, timeout, out of memory, a console end)
  discards the edit. So does a storage lineage change before sealing.
- A write grant needs a plain foreground `run` on an image with the
  brokered filesystem, because the draft belongs to the controller's
  foreground sandbox. It is refused (`write-needs-foreground-launch`)
  together with spawn or thread grants, with core placement, and for a
  job (`start`, `--keep`, a pool). On the multiprocessor console a plain
  `run` with a write grant runs in the foreground, not as a job. Images
  without the brokered filesystem refuse it as `capability-not-granted`.
- The foreground sandbox's replacement can grow past one mailbox with
  `GU_WRITE_APPEND`. The system setting `launch.draft_bytes` is sampled
  at admission. A refused chunk leaves earlier chunks staged. Above
  256 KiB the controller streams by target identity and publishes the
  receipt in the same transaction. Other sandboxes stage at most 4 KiB.

The SDK call is `en_cap_write`. Several edits per launch, writable
directory grants, drafts from background jobs and durable write grants remain
separate work.

### One-core child sandboxes

The console adds the right to create a child with `--grant spawn`. The
program passes an executable file handle it already holds, explicit file
handles to share, a subset of its capability bits, and bounded time and
anonymous-memory allowances. The child's image, stack and page-table frames
also come out of the parent's backing budget. It begins with the inert
`<child>` label, not a path, and no storage session.

The resident alternates runnable members of the foreground process tree at
trap and local-APIC slice boundaries. A borrowed CPU allowance returns only
its unused part. A child handle is local to the parent: wait with zero to
poll, wait within a positive timeout, request termination, or close a
terminal handle. Completion is recorded after descendant cleanup, frame
reclamation and lease release. Ordinary `GU_VM_MAP` can still refuse
without ending a program; `GU_VM_MAP_REQUIRED` requests an out-of-memory
end on refusal. Ending a parent ends all descendants before the parent.

Each tree can hold eight child entries, including uncollected terminal
handles, within a 16-entry system table and the frame and CPU budgets.
In the one-core build, raw key reads are nonblocking while peers are live
and blocking line input is refused in that case. The one-core console
does not run concurrently with its foreground tree.

### Threads on one core

The console adds the right to create secondary threads with `--grant threads`.
`en_thread_start` gives a thread its own saved registers, a guarded stack,
and a separate resident mailbox connection, inside the sandbox's shared
address space. Use the native SDK on the assigned stack for mailbox calls.
A sandbox may have six secondary threads live. Their stacks and mailboxes
are charged to the common memory budget, and APIC/CPU time and the wall
deadline are common too. Returning from a secondary thread frees its own
frames; a fault in any thread ends the sandbox when all its threads are
stopped. Threads in one sandbox are not security compartments.

### Q35 AP and pool console

The opt-in `guest-native-smp-probe` image schedules `run` and `start` as
jobs and returns the console prompt immediately, including when a job
runs on the boot processor. Both accept `--ap N` or `--pool ID`.
`run --grant input` can accept virtual input supplied by the controller:
`input JOB TEXT` answers a pending line read; `key JOB CODE [ASCII]` sends
a key-down event to a job that has requested key capture. The job does
not take over the controller's keyboard. `start` does not accept an input
grant. Output is buffered per sandbox into bounded lines.

`jobs`, `end JOB`, and `revoke JOB HANDLE` list jobs, retire a tree, and
invalidate an explicit file grant and its derived grants. All are controller
operations. Launch file pins coexist with a retained working copy snapshot;
publication still requires the controller and never exposes staged bytes
to a stored launch's committed view.

An AP that does not acknowledge departure within the watchdog window is
removed from scheduling. The affected sandbox ends with `core-offline`;
unconfirmed register images, page tables, mapped frames and their ancestor
accounts are quarantined until reboot. The console and unaffected APs
continue. Any quota guarantees relying on the lost shared capacity are
degraded until the operator changes the configuration. The resident does
not infer safety from a late AP return.

`pool show` lists the usable worker-core mask, the shared set, and pool
configuration. Masks in commands are decimal bitsets: `2` is worker slot
1, `4` is slot 2, and `6` is both. Bit 0 is not assignable. Commands:

- `pool dedicated ID MASK [isolated|fixed|lend|borrow]`; absent a flag,
  lending and borrowing are both enabled.
- `pool shared MASK` chooses the common quota set.
- `pool quota ID MILLICORES [fixed]`; a fixed quota does not borrow.
  Updates to a live quota take effect at the next period.
- `pool move JOB ID`, `pool weight JOB WEIGHT`, and `pool drop ID`.
  Live moves and resizes take effect at a slice boundary. A busy pool
  cannot be dropped. A resize cannot displace an active dedicated carve.

A parent in a dedicated pool may set the spawn request's
`dedicated_subset` to a proper subset of the cores available to it.
The child uses only that carve, and the parent cannot run there while
the carve is live. A sole quota holder can set `quota_subset` instead, in
millicores. The delegated quota takes effect at the next period and is
subtracted from the parent's allowance while the child lives. Moves or
quota changes that could invalidate a live sub-quota are refused. A nonzero
child `weight` sets its weight within the pool. Nothing about placement grants storage, publication or input access.
APs calibrate the local xAPIC timer against the reference clock and bill
a common time unit. They can answer authorized clock calls and small
read-only VM queries within the admitted slice. The boot processor
continues to own effectful system calls, storage, and publication and
sleeps interruptibly when waiting for background work. The ordinary
one-core image keeps its existing foreground behavior.

**The default grant is console output only.** Console output cannot be
removed. `--grant` can add input, clock, random or the explicitly scoped
file and directory grants described above. A plain foreground launch on
the brokered image can also request [`write:/work/PATH`](#write-grants-a-proposal-not-a-publication).

**Every launch has private leased memory and an immutable executable view.**
The image is copied from the pinned file into frames the worker leases from
one fresh allocation; writable segments, BSS, stack and anonymous mappings
use private frames. The optional write grant lets the program
propose one file edit; only the controller can publish it. It does not
create an M105-style copy-on-write filesystem working copy.

**Bounded budgets.** These bounds are prototype manners, kept small for
borrowed virtual machines; [the purpose](purpose.md#size) is for limits
to come from the machine and the sandbox's budget. The limits below are
generated from the current implementation. The controller's
[operator limits](workbench.md#operator-limits) govern new admissions.
Use `limits show` for the running values. Each launch receipt includes
the admission policy revision and the requested and admitted budgets.
The program receives its own budgets in the startup record. The total
managed CPU tick count is 64-bit. Each timer slice remains bounded.

<!-- BEGIN GENERATED LIMITS: launch -->

| Limit | Value |
| --- | --- |
| Arguments, including `argv[0]` | 8 |
| Bytes per argument | 64 |
| Total argument bytes | 256 |
| Startup capability table slots | 13 |
| Direct file grants per launch | 4 |
| Directory grants per launch | 1 |
| Simultaneously open files from a directory grant | 4 |
| Proposed file edits per launch | 1 |
| Factory default anonymous budget | 1 MiB |
| Architectural maximum anonymous budget | 504 MiB |
| Resident console output per period | 1 KiB |
| Factory default finite deadline | 2,000 ms |
| Factory maximum finite deadline | 60,000 ms |
| Default resident CPU allowance per period | 10 ms |
| Maximum resident CPU allowance per period | 50 ms |
| Resident kernel entries per period | 1,024 |
| Launch calls per period (`launch.calls_per_period`) | 16,384 (setting, 16 to 16,384) |
| Foreground draft bytes (`launch.draft_bytes`) | 1 MiB (setting, 4 KiB to 4 MiB) |
| Launch console output per period (`launch.output_per_period`) | 72 KiB (setting, 1 KiB to 72 KiB) |
| Kept job records per volume | 8 |
| Accounting period | 100 ms |
| Anonymous address range | `[0x60800000, 0x80000000)` |
| Maximum admitted ELF file size | 4 MiB |
| Maximum file-backed image pages | 1,024 |

<!-- END GENERATED LIMITS: launch -->

The anonymous budget covers reservations, secondary thread stacks and
mailboxes, and zero-filled statics. A launch must take its fixed frames,
but does not reserve physical frames for that entire budget. A permitted
first touch takes a zeroed page and any needed leaf table; exhaustion
ends the program as `out-of-memory`. Zero-filled statics do not count
toward the file-backed image limit; see [memory stage M2](native-memory-plan.md#m2-as-built).

## Pin, check, load

1. The path must be under `/work/`.
2. The resident opens one immutable file lease. The committed object's
   generation, object identity, root identity and storage lineage are
   recorded — this is the pin.
3. The layout is checked through that lease with the same bounded planner
   M106 uses, reading only the ELF header and program-header table.
4. The pin is verified again immediately before the load. A generation,
   identity or lineage that changed since the check is a refusal; the
   launched bytes are never a file the controller did not check.
5. The same lease feeds the loader. `gu_rt_prepare_read` reads program-header
   payload straight into the worker's private image frames page by page, so
   there is no full-size resident copy, and the frames hold the checked bytes.
6. The start-up record is built in the program's stack from the contract
   above. Nothing is shared with the resident afterwards.

A read that stops early, a plan that does not parse, and a refused pin all
leave the image window unmapped: a refusal changes no page table and consumes
no frame.

## The command

```text
run [--grant LIST] [--time MS] [--memory BYTES] /work/PATH [ARG...]
```

`argv[0]` is the path as typed. Each refusal path has its own logged reason:

| Reason | Cause |
| --- | --- |
| `path-outside-work` | the path is not under `/work/` |
| `path-too-long` | the path exceeds the argument bound |
| `file-unavailable` | no such file, or not a regular file |
| `identity-unavailable` | the volume is still on positional IDs (new volumes start with stable identities; run `namespace enable` on an older one), or its lineage is not yet published |
| `unsupported-layout` | the bounded planner refused the layout |
| `file-too-large` | the declared size exceeds the admitted ELF file-size limit |
| `changed-since-check` | generation, identity or lineage moved after the check |
| `over-budget` | an argument, the image, the time or the memory bound |
| `invalid-option` | an option value that does not parse, or `--time 0` |
| `time-source-unavailable` | the monotonic clock is not calibrated, so no deadline can be enforced |
| `limits-unreadable` | the saved launch policy could not be read or validated |
| `time-budget-unavailable` | the deadline would overflow the monotonic clock |
| `capability-not-granted` | an unknown grant, or a file grant outside `/work/` |
| `worker-draft-pending` | a sealed draft must be resolved first |
| `storage-unavailable` | the filesystem is not ready |

A program that reaches for an ungranted capability is refused by the
resident, not by its own bookkeeping: the call reports failure and the
resident logs `EIDOLON_LAUNCH_DENIED op=… capability=…`.

## Exit, accounting and receipts

`EIDOLON_LAUNCH_BEGIN` reports the path, `argc`, image pages, handle count
and generation. `EIDOLON_LAUNCH_END` reports the status, the end cause, the
generation and a receipt serial. The end causes are `exit` (the program's own
bounded status), `fault`, `timeout`, `out-of-memory`, `storage-error` and
`runtime-image`.

**The memory budget limits virtual reservations.** A map that would
exceed `memory_bytes` fails and the program decides what to do. Unmapping
releases the reservation and any backing. Input does not reset the
budget. The end line and receipt count budget refusals as
`maps-denied=N`. A permitted first touch that cannot get backing ends
the sandbox as `out-of-memory`, the same end cause used when fixed
frames cannot be acquired at launch. Unreserved and forbidden accesses
remain faults. `storage-error` is a payload read failing part-way.

**Calls and output are rates, not totals.** Every launch that is not
resident, foreground or background, gets a call window and a console
output share for each 100 ms [accounting period](#the-contract): by
default 16,384 calls and 72 KiB, set system-wide by
`launch.calls_per_period` and `launch.output_per_period`. The rates are
read when the launch starts, and its children inherit them.

- A launch that has used its period's share waits for the next period.
  It is not ended, and nothing it wrote is dropped. A write that runs past
  the share is made whole, and the excess comes out of the next period.
- The launch's deadline bounds the whole run, including its waits.
- The end line and receipt count how often the launch waited, as
  `throttled=N`, when it waited at all.
- Typed input does not renew a launch's window. Only the period does, so
  a job that is never given input has the same allowance as a foreground
  program.
- A write longer than one mailbox (4 KiB) still ends the launch as
  `output-limit`.
- Shell sandboxes keep budgets that renew on each input.

**`--time` must be positive.** A nonresident launch runs with a finite deadline,
including while it waits for a line or a key: a wait ends when the deadline
passes and the launch ends as `timeout`. The deadline, not input, bounds a
launch's CPU: a launch that never reads input computes until it. On a
kernel without application-processor execution the CPU runs in slices of
about 1.44 s, renewed until the deadline, and the deadline is checked at
the end of a slice or at any earlier interrupt, so such a launch can run
up to one slice past it. `--time 0` is refused as
`invalid-option`, and a launch is refused as
`time-source-unavailable` when the monotonic clock is not calibrated.

**A resident launch has no deadline.** On the multiprocessor image,
`start --resident [--keep] [--cpu-ms MS] [--grant LIST] [--memory BYTES] PATH` runs a
background program with `time_ms=0`. Instead of a deadline it gets its own
allowances per [accounting period](#the-contract): the CPU, kernel-entry and
output allowances listed above. First-touch memory faults count toward
kernel entries and are reported as `backing-faults`; an exhausted budget pauses it
until the next period, and output past the budget is dropped. Memory is the
usual fixed budget. It ends when it exits or the console runs `end ID`.
`--time`, `--cpu-ms` without `--resident`, a foreground `run`, core
placement, `--pool`, and the spawn and threads grants are refused as
`invalid-resident-options`. Constants are in `guest/launch.h`.

### Kept jobs

`start --resident --keep …` saves a launch recipe in `/system/jobs` on
the mounted volume. It takes the same options as a resident launch.
Plain `start --resident` remains boot-local. `jobs` lists their durable IDs, restart counts and current
live IDs, if any. Those two kinds of IDs are separate: `end LIVE_ID`
ends only the current launch; `forget KEPT_ID` removes only the recipe
(`forget all` removes every recipe).
To revoke a live grant from a kept job, forget the recipe before using
`revoke LIVE_ID HANDLE`, so the revoked authority cannot return at boot.

Each boot tries the recipes after mounting storage and before presenting
the prompt. The saved executable must still be at the recorded path,
with the same stable object identity and the same bytes. Rewriting the
same object does not bypass that check. Explicit file grants are checked
the same way; a directory grant must still resolve to the same directory
binding, but its contents may change. No live handles are saved.
Arguments, capability selection, memory and CPU budgets, and the resolved
model wait (where available) are retained. A refusal is logged alongside
the kept job's boot attempt and leaves the recipe intact for inspection
or removal. A missing or changed executable is not substituted.

Guest call 30 (`GU_JOB_START`) returns 0 for the first kept launch and
the durable restart count thereafter, or `GU_JOB_NOT_KEPT` (all bits set)
when the current program is not kept. The controller publishes the
record or count before making the prepared job runnable. A loss of power
after publication can therefore consume a count before the first guest
instruction. It is a fresh launch, not a resumed process or an
exactly-once execution guarantee. The job file is controller-owned data
on the trusted volume, not an authenticated instruction from another
system. An unreadable or invalid table leaves the console available
without starting any of its jobs; `jobs`, `forget` and `start --keep`
report why, and `forget all` publishes an empty table in its place.
`forget all` also clears every recipe from a valid table without ending
the live launches. The table is read again whenever the volume has been
remounted, as after an NVMe recovery, so kept jobs stay manageable
without a reboot.

Run `make check-guest-kept-jobs` to verify three cold restarts and refusal
paths under Q35 with both supported sector sizes.

**Resident lines start on their own row.** When a program's output does not
end in a newline, the resident ends that line before writing a denial,
revocation or exit line, so no `EIDOLON_*` line shares a row with program text.

Every path — exit, fault, timeout, out-of-memory, an admission refusal and a
decoded processor fault — returns the image, stack, mailbox and page-table
frames to the resident baseline before the end line is printed, as #32's
lease rules require. `launch receipts` prints the bounded boot-local ring of
the last four receipts. A receipt is not durable: the boot-local ring is
empty after a cold restart. A normal launch writes no filesystem record;
a kept launch publishes its recipe or restart count independently of the receipt ring.

## Verify

```sh
make check-guest-launch
```

The host test builds its own fixture, so it needs neither a linker nor a
target compiler: it proves that the pinned-file frames equal the span load
page for page, that a refusal at the header, the table or either payload
changes no page table, and that the start-up record, its handle table and its
strings land inside the program's stack within the argument contract.

`run` is part of the default native image (`guest-native-source`, and the
identical `guest-native-broker-fs`); `guest-native-launch` adds the fault
fixtures. The Q35 gate runs both images on both 512-byte and 4 KiB NVMe
namespaces; the fixture-only cases run on the test image. A complete
release claim requires a passing Q35 run; syntax-only or host-only checks do
not establish that result:

- a valid program runs with its arguments and the default console-only grant,
  and an explicit `--grant` adds exactly the named authority;
- an ungranted clock, input, storage or file request is refused, and an
  ungranted file, an unknown grant and a grant outside `/work/` are refused by
  the controller;
- truncated, malformed and changed-after-check files are refused without
  being entered, and the rebind that proves the last case is a real new
  generation;
- exit, processor fault and timeout each return the full frame baseline, with
  no filesystem writes;
- a map past the memory budget fails, the program carries on and exits
  normally, `maps-denied` records the refusals, unmapping makes room again,
  and reading input does not reset the budget; `--time 0` is refused, and an
  unanswered input wait ends as `timeout`;
- no resident line runs into program output;
- an injected segment read failure recovers to the baseline and permits a
  subsequent valid launch;
- on the brokered image, a nonzero-offset write proposal leaves the disk
  unchanged before commit and after discard. An explicit commit publishes
  exactly one generation. Restaging the same edit and committing with the
  same operation ID returns the original receipt without a write. Reusing
  that ID with the same bytes at a different offset is refused and does not
  change the original publication. After a cold reboot the receipt and
  exact file bytes still agree, including the untouched prefix and suffix. The gate also verifies a two-byte write
  spanning a 4 KiB filesystem block boundary and checks that a staged edit
  leaves no publishable draft, storage receipt, or disk change after a
  processor fault or timeout;
- the same program runs again after a cold reboot, where the boot-local
  launch receipt ring is empty.

## Not claimed

Launches have no ambient namespace or shared memory between processes.
File grants are boot-local; a child can receive only a subset of its
parent's delegable grants. Storage commit receipts are distinct from the
boot-local launch receipt ring. Retry and reboot behaviour for a partially
written executable file is not a launch durability claim. Durable launch
receipts, a native C library and the Linux personality remain separate
work; self-hosting goes through [Lub](lub-design.md).

The resident image also supports [restore points and scoped standing approval](restore-points.md) on a volume with recyclable pins.
