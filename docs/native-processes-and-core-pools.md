# Processes, threads and core pools (specification)

[Future systems plan](future-systems-plan.md) · [M107 launch contract](native-launch-contract.md)

**Status: scoped Q35 implementation.** The one-core native runner selects a
sandbox record for grants, drafts, request budgets and its private address space.
The trap entry saves registers, floating-point state and FS base into the selected
thread; its kernel continuation belongs to the executing CPU. Authorized
stored launches can create bounded child trees and secondary threads.

The opt-in `guest-native-smp-probe` image brings up application processors
after ExitBootServices and runs native ring-3 slices on them. The boot core
owns the console and executes allocator, broker, filesystem and receipt
work serially. APs execute bounded slices, including authorized clocks
and small read-only VM queries, and return effects to the boot processor. Jobs
on separate APs can run concurrently, including sibling threads. Before
dispatching a trap that could change sandbox mappings or grants, the
resident interrupts and drains that sandbox's outstanding AP slices.
The guest mappings are non-global and PCID is off: each AP's return to
its resident CR3 invalidates the old translations before acknowledgment.
A non-acknowledging AP is removed from scheduling without halting the
console or peers. Its sandbox ends; the unconfirmed backing, thread
records and charged ancestry are kept until reboot. An isolated AP
fixture also tests interrupt, invalidate and remap before test-page reuse.

Pool topology is accepted only when the enabled CPUs report consistent
physical-core groupings. The boot physical core is reserved; a pooled
physical core currently runs one logical processor and parks its SMT
siblings. Quotas use conservative, bounded APIC-timer reservations in
100 ms periods. Each xAPIC timer is measured against the boot reference
clock; AP-local counts are converted to common charge units. Unreliable
calibration is refused rather than assuming a QEMU timer frequency. There is no physical-machine or other hypervisor
guarantee. A dedicated holder can carve a disjoint core subset; a sole
quota holder can delegate a sub-quota effective from the next period.
Nested mixed-kind pools, thread priorities and quota isolation are not
exposed.

## Goals

- Many CPUs inside one sandbox (threads), many sandboxes at once, and
  sandboxes sharing a pool of cores.
- A pool is either **dedicated cores** or a **quota of core time**, chosen
  per pool. One sandbox or a group of sandboxes uses a pool: three sandboxes
  on 4 cores, one sandbox on 2, four sandboxes on 2.
- Pools resize while their sandboxes run.
- Idle cores are lent and reclaimed, so cores held back unassigned (for
  example two) are used ad hoc by whichever pool is busy.
- A program starts another with a subset of its own authority and sees how
  it ended.

## Objects

| Object | Holds | Created by |
| --- | --- | --- |
| **Core pool** | a kind (dedicated or quota), a size, lending settings, and its member sandboxes | the console; a holder may carve a sub-pool from its own pool |
| **Sandbox** | one address space, one handle table, one memory budget, one CPU-time budget, one storage session or working copy, and its threads | the console (`run`) or a parent (spawn) |
| **Thread** | registers, FPU/vector state, a user stack, a kernel stack, a state and a home pool | its sandbox, within its pool |
| **Child handle** | the right to wait for, query and end one child sandbox | returned to the parent by spawn |

The kernel keeps one record per sandbox and one per thread. Nothing that
belongs to a sandbox (draft, sealed state, grants, key capture, budgets,
receipt) lives in a global; nothing that belongs to a thread (saved
registers, the slice in progress) lives in the sandbox record.

## The machine's cores

Each core belongs to exactly one of:

1. **The console reserve.** At least one core is reserved for the console
   and the kernel's own services. It is never lent, so the console can
   always answer, approve, refuse or end anything, however busy the rest of
   the machine is.
2. **A dedicated pool.** The pool owns these physical cores. Hyperthread
   siblings are never split between pools: a pool owns whole physical
   cores, so two pools do not share a core's caches and execution units.
3. **The shared set.** Quota pools run here. A quota pool is guaranteed a
   fraction of the shared set's time per scheduling period, for example
   "1.5 cores", and may run on any shared core. The console refuses a quota
   that would make the guarantees on the shared set exceed its size.
4. **Unassigned.** Held back by the console and owned by no pool. These are
   lent ad hoc (below). Unassigned cores and the unused part of the shared
   set are the machine's spare capacity.

A machine might be: core 0 for the console; cores 1–4 a dedicated pool
shared by three sandboxes; cores 5–6 a dedicated pool for one sandbox;
cores 7–10 the shared set with a quota pool of 2 cores for four sandboxes
and another of 1.5; cores 11–12 unassigned.

## Scheduling inside a pool

- A pool's threads run only on its own cores (dedicated) or on the shared
  set within its quota (quota), plus any cores it currently borrows.
- Sandboxes in one pool share it by **weight**, set by the console or by the
  parent that placed them. Threads of one sandbox share that sandbox's part
  equally unless the sandbox sets thread priorities inside it.
- A sandbox with several threads may run them on several of the pool's
  cores at once. A sandbox may have more threads than its pool has cores;
  they take turns.
- The scheduler never moves a thread to a core outside its pool except to a
  borrowed core.

## Lending

Lending follows the decided contract: capacity beyond a guarantee is lent
only with a reclamation mechanism and deadline.

- **Who lends:** unassigned cores always; the unused part of the shared set
  always; a dedicated pool's idle cores when its `lend` setting is on.
- **Who borrows:** a pool whose runnable threads outnumber its cores, when
  its `borrow` setting is on.
- **Reclamation:** an owner that wakes takes its core back at the borrower's
  next timer slice, at most one slice later (the slice is the deadline, a
  few milliseconds). Unassigned cores are reclaimed when the console assigns
  them. A borrowed slice is charged to the borrower's CPU-time budget.
- **Isolation:** a pool marked `isolated` neither lends nor borrows, and
  its cores run nothing else. Handing a core between pools that are not
  isolated still flushes per-core state that would leak across sandboxes
  (TLB entries for the old address space, the branch predictor where the
  CPU supports it).
- **Never lent:** the console reserve, and anything the frame model's
  recovery reserve depends on.

Defaults: `lend` on and `borrow` on, except for `isolated` pools.

## Live resizing

The console may at any time:

- grow or shrink a dedicated pool, move a core between pools, or return a
  core to unassigned;
- change a quota or a weight;
- move a sandbox to another pool.

Shrinking a dedicated pool moves the threads on the removed core to the
pool's other cores at their next slice; a pool cannot shrink below one core
while it has sandboxes. A new quota takes effect at the next scheduling
period. Resizing changes where and how much a sandbox runs, never what it
may do. Each change is logged with its time.

## Spawning and delegation

- A sandbox holding the `spawn` capability may start a stored program as a
  child. The executable is named by a file handle the parent holds, never
  by a path.
- **Subset rule.** The child receives only handles the parent holds and
  passes explicitly; at most the parent's remaining memory and CPU-time
  budgets, which are subtracted from the parent while the child lives; and
  either the parent's pool or a sub-pool carved from it. A child can never
  reach a core, a byte of memory, a file or a device its parent cannot.
- **Pinned grants.** A delegated file grant is pinned like the executable,
  so the bytes a parent and child read cannot change under either. This is
  the follow-up M107 recorded for concurrent launches.
- **Ending a child.** The child handle can wait for the child's end with a
  timeout (zero to only check), and can end the child. The end is a record:
  exit status, or the fault, timeout, out-of-memory or ended-by-parent
  reason, and the receipt.
- **Trees.** Ending a sandbox ends all its descendants first. A child whose
  parent ends is ended too; there are no orphans. Budgets lent to a child
  return to the parent when it ends.
- **Outliving the creator.** A [graph of connected jobs](workspace-graph-plan.md#9-graph-ownership-ordinary-automation-and-optional-agents)
  that is approved to outlive the program that made it is not an exception
  to the rule above. It is launched from its definition under a separate
  owner with its own approved budget, as a
  [kept job](native-launch-contract.md#kept-jobs) is, and is never a child
  of its maker. Moving a running child to a new owner is not supported.
- **Storage authority does not grow.** Publishing stays with the console
  (below). A child receives no storage session unless the parent passes a
  narrower one it holds.

## Threads

- A thread is created by its own sandbox, inside its own pool. It shares the
  sandbox's address space, handles and budgets.
- A sandbox's memory budget covers all its threads. Its CPU-time budget is
  the sum of time used by all its threads, on all cores, including borrowed
  ones. Its wall-clock deadline (including input waits) is per sandbox.
- A fault in one thread ends the sandbox, as a fault ends a worker today.
  Compartments that survive a sibling's fault are F2 milestone 9, not this.
- Unmapping memory that another thread may have cached is complete only when
  every core that ran the sandbox has dropped the mapping (below).

## Revocation across cores

Ending a sandbox, revoking a grant or unmapping memory:

1. marks the sandbox (or mapping) revoked so no core starts a new slice in
   it;
2. interrupts every core currently running one of its threads and waits
   until each has left it;
3. invalidates the affected translations on every core that may cache them;
4. only then reclaims frames, closes handles and writes the receipt.

No frame is reused, and no receipt says "ended", before step 3 completes.
The tests prove it with a thread spinning on another core while it is
ended.

## The console's authority

- The console remains the only publisher. A worker's `:commit` pauses only
  the asking thread's sandbox; every other sandbox keeps running.
- The console no longer needs all workers stopped to run. Publication takes
  the filesystem's commit lock; drafts and sessions belong to their
  sandbox.
- Creating pools, assigning unassigned cores, raising a quota and
  granting `spawn` are console decisions.

## Implementation order

1. **Per-sandbox and per-thread records** (no behaviour change, one core):
   move today's single-worker globals into the two records. `revoke()`
   becomes "end this sandbox".
2. **Spawning on one core:** child handles, the subset rule, pinned grants,
   trees and waits. Tests interleave parent and child at every slice
   boundary so ordering bugs surface before a second core exists.
3. **Threads on one core:** creation, shared budgets, fault ends the
   sandbox.
4. **Second core** (section 8 milestone 1), then the frame pool, receipts
   and filesystem locked; the native suite on 1, 2 and 4 virtual CPUs.
5. **Core pools:** dedicated and quota pools, weights, the console reserve,
   unassigned cores, live resizing.
6. **Lending and revocation across cores:** borrowing with slice-deadline
   reclamation, isolation, and shootdown tests.

## Acceptance tests (by step)

- A child given a subset of grants is refused everything outside it; its
  budgets cannot exceed the parent's remainder.
- Exit, fault, timeout, out-of-memory and ended-by-parent each return every
  frame and budget, and end every descendant.
- A pool of N dedicated cores never runs a thread outside them unless it
  borrows; an isolated pool never borrows or lends.
- A quota pool receives its guarantee within a tolerance under contention,
  and no more than its guarantee plus borrowed time.
- An owner reclaims a lent core within one slice.
- Resizing a pool while it runs keeps every thread running and changes no
  authority.
- Ending a sandbox whose thread is spinning on another core leaves no core
  in it, and no stale mapping, before its frames are reused.

## Decisions taken

- A pool is either dedicated cores or a quota of core time, chosen per pool,
  used by one sandbox or a group of sandboxes (Earnest, 2026-12-04).
- Pools resize live (Earnest, 2026-12-04).
- Idle cores are lent with reclamation, so held-back cores are used ad hoc
  (Earnest, 2026-12-04).

## What live connections will add

Not designed here, but the records and calls above must leave room for the
[live connections plan](live-connections-plan.md). That plan's sandboxes are
[home sandboxes](sandbox-homes.md), not this document's one address space
per running program, so two programs from one home sandbox can be connected
without crossing a boundary in its sense.

- **Waiting on several things at once.** Nothing in the native interface
  waits for whichever of several inputs, children or timers comes first. A
  program with two inputs needs it, and so does any loop.
- **A budget over a group that is not one tree.** Budgets here follow
  parent and child. A graph can join jobs from different trees, so it needs
  its own total, and spawning or replacing jobs must not reset it.
- **Shared jobs.** A job has one owner and one budget however many graphs
  use it. Work done to answer a request is charged to the requester, as in
  [the Eidolon protocol](eidolon-protocol.md#requirements) (R7).
- **Suspension.** A finite launch that exhausts its budget ends. For a graph the
  agreed starting policy is to suspend and notify where that is safe, keep
  its memory for a limited time, then release it. No suspended state exists
  yet; a single launch keeps today's behaviour.

## Decisions still open

- How many cores the console reserve takes on large machines.
- Whether a sandbox may set thread priorities, or only the number of
  threads.
- Whether a parent may give a child a pool *kind* different from its own
  (a dedicated core carved out of a quota pool cannot exist; the reverse
  can).
- Whether CPU time is billed for time spent waiting on the console's
  publish prompt.
