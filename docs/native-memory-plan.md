# Memory for programs: from 20 MiB to what the machine has

[What Eidolon is for](purpose.md#size) · [Launch contract](native-launch-contract.md) · [Lub convergence](lub-convergence.md) · [Review of 7 December 2026](review-2026-12-07.md)

**Status: M1 and M2 built within the current 504 MiB program limit.**
M3 to M5 are plans. The table below is the state before M1; see
[M1 as built](#m1-as-built) and [M2 as built](#m2-as-built) for the
changes. The original plan was written on 7 December 2026 from
`82737dc`.

## Goal

A program may use the memory the machine has, within the budget its
sandbox is given. In today's 512 MiB test machines that means hundreds of
megabytes, not 20. The same design must not stand in the way of the
[server-scale case](purpose.md#size) later.

Making things smaller is welcome too, so long as no feature, function or
comfort is lost. This plan removes limits that are only manners; it does
not ask anything to grow.

**The rule (Earnest, 7 December 2026):** a program is given the memory
it needs, gets more as it needs more, and gives back what it is not
using when something else needs it. Nothing is set aside in fixed shares.

## Where the limits are today

A test machine already has 512 MiB. Eidolon uses about 25 MiB of it for
programs. Four fixed numbers decide that.

| Limit | Value | Where |
| --- | --- | --- |
| Frames programs can draw from | 5,120 (20 MiB), a compile-time count | `FP_CAPACITY`, `guest/frame_pool.h` |
| A program's address range | `[0x60000000, 0x63000000)`, 48 MiB, mapped by 24 page tables fixed at start | `PDIRS`, `GU_RT_LEAVES`, `guest/runtime.c` |
| Memory a program can map | 4 MiB at `0x60800000` and 16 MiB at `0x62000000`; nothing between | `gu_rt_pages`, `guest/runtime.c:581–583` |
| Record of each mapped page | A flat table of 5,120 entries in every address space | `leases[GU_RT_BACKING_PAGES]`, `guest/runtime.h` |

Two more follow from them:

- **Zero-filled statics count as image pages,** so they must fit the
  4 MiB image limit (1,024 pages). The Lub compiler declares about
  167 MiB of them, which is why it cannot be loaded.
- **The budget ceiling is 40 MiB,** twice what can be mapped
  (`GU_LAUNCH_MEMORY_MAX`).

One fact makes the first step small. Each sandbox already has its own
page directory for the range from 1 GiB to 2 GiB, and the program range
starts halfway up it. The upper half of that directory, from
`0x60000000` to `0x80000000`, is 512 MiB. The range can grow to fill it
without changing the top of the page-table layout.

## Stages

Sizes are relative: S, M, L.

**M1. Use the machine's memory, up to 512 MiB (M).**

- The program range becomes `[0x60000000, 0x80000000)`. Its page tables
  are taken from the pool when first needed and charged to the sandbox,
  in place of 24 fixed ones.
- A program may map anywhere in the anonymous part of that range. The
  two-range rule goes. The embedded Luau worker keeps its two arenas
  where they are.
- The record of mapped pages is allocated with each page table, not as
  one flat table per address space.
- The pool takes all the free memory the firmware reports, less the
  kernel's own needs and the recovery reserve, in place of the fixed
  5,120. Its descriptor table is sized for the machine.
- Zero-filled statics are mapped as anonymous memory under the memory
  budget, not as image pages. The 4 MiB limit then applies to what is in
  the file.
- The budget ceiling rises to match what can be mapped.

*Done when,* on Q35 with 512 MiB:

- a stored program maps 400 MiB, writes every page, reads it back, unmaps
  it and exits, and every frame returns to the baseline;
- a map anywhere in the range succeeds within budget, and one past the
  budget fails as it does today;
- two launches that together ask for more than the pool holds are both
  refused or served cleanly, and the recovery frames are never touched;
- the Lub compiler, unchanged, is admitted, runs as a stored program and
  compiles a small program;
- every existing gate passes, including the opt-in multiprocessor image.

**M2. Memory that costs nothing until touched (M).** A map reserves
against the budget; a frame is taken and zeroed at the first touch, by
the page-fault handler. A touch that cannot be served ends the program
as out of memory. *Done within today's address window when* a program
reserves 500 MiB, touches 1 MiB and is charged for 1 MiB of private data;
and a launch with 300 MiB of statics runs within the default two seconds.
The original 1 GiB sparse map and 1 GiB Lub statics cases require M5's
larger window.

**M3. Giving memory back (M).** When the pool runs short, memory moves
to whoever needs it, in this order:

1. Memory reserved but never touched is not held at all (M2 gives this).
2. A program is asked to return what it is not using, and its allocator
   unmaps free pages. The request reaches the program at a native call
   or a yield point, never as a write into its memory, so a recorded run
   still replays ([Lub decision 0003](https://github.com/Earnest-Williams/lub/blob/main/docs/decisions/0003-polls-count-down.md)).
3. A sandbox holding more than its guarantee, which does not return it by
   a deadline, loses it: eviction, then the end of the program. This is
   the future plan's decided rule that capacity beyond a guarantee is lent
   only with a way and a deadline to reclaim it
   ([section 5](future-systems-plan.md#5-an-interface-for-agents-l)).

A sandbox's guarantee is never taken. The recovery reserve is never lent.

*Done when* one program holds freed but still mapped memory, a second
needs it, and the first is asked and returns it; a program over its
guarantee that ignores the request is ended at the deadline; and a
program within its guarantee is never asked for more than it offered.

**M4. Limits are settings (S).** Each sandbox's guarantee and ceiling
come from [settings that inherit](future-systems-plan.md#4-settings-that-inherit-m):
system, then sandbox, then launch. The default ceilings stay small, which
keeps the manners on borrowed machines. *Done when* one image runs the
gate with small defaults and a 400 MiB launch with the setting raised.

**M5. Past one page directory (L).** Programs move out of the low
identity-mapped region into top-level slots of their own, 512 GiB each.
Large pages (2 MiB, then 1 GiB). Mapped pages recorded as ranges, not one
entry per page. Placement across sockets. Objects mapped from storage and
paged in. This is the server-scale case and the review's G9. It needs
its own design before work starts.

**Order:** M1, M2, M3, then M4 and M5 in either order.

## M1 as built

Each done-when item has a test:

| Item | Test |
| --- | --- |
| 400 MiB mapped, written, read back, returned | `check_guest_launch.py`, `map-big` |
| a map anywhere in range succeeds; outside it, refused | `map-anywhere`; past the budget, `map-big` and `oom` |
| more than the pool holds is refused cleanly; two launches over the pool on the multiprocessor image; recovery frames untouched | `large_memory` in `check_guest_launch.py` |
| the Lub compiler, unchanged, admitted and compiling a small program | `tests/check_guest_lub_compiler.py`, workflow J7 |
| every existing gate | CI on each pull request |

Where the build differs from the plan above:

- **No lease table at all.** A page's lease is rebuilt from its
  page-table entry and the pool's own record (`fp_lease_at`) and checked
  against the owner. Each address space is about 120 KiB smaller.
- **Mapped runs join.** The pool kept one descriptor run per mapped
  page, and every split or join moved all the runs after it. That was
  fine at 5,120 frames and quadratic at 100,000. Mapped neighbours now
  share a run.
- **Empty page tables are given back.** A leaf table that no longer
  maps anything returns to the sandbox's account at once. As first
  merged it stayed until the program ended, so a program that mapped and
  unmapped across many 2 MiB regions used up its budget on page tables
  and then could map nothing (found and fixed the same day).
- **Runs stay where they are.** A run lives in the descriptor slot of
  its first frame, with an index of run starts above it, so splitting
  and joining move nothing (#68). Before, unmapping every other page of
  400 MiB from the top down took about 15 seconds; now 0.04.
- **Threads count against the memory budget in the kernel.** Before,
  the frame account limited them implicitly. It now also holds a
  launch's page tables, so it is no longer the limit.
- **Only stored programs move statics.** Embedded images keep their
  zero-filled pages as image pages, so the Luau worker's accounting does
  not change.
- **The shadow needs no new check.** Every test machine has 512 MiB.
  Everything the trap path touches while a sandbox's page tables are
  active is static data in the kernel image, which the existing
  image-range check keeps out of the program range.
- **Larger machines.** Firmware loads the kernel image about 33 MiB
  below the top of low memory, or above 4 GiB on a 4 GiB machine. As
  first merged, M1 therefore stopped machines of 2 GiB and 3 GiB at
  `EIDOLON_GUEST_IMAGE_RANGE_REFUSED` (4 GiB never started). Now the
  seed moves the image below `0x60000000` before anything else runs
  (`move_below_ceiling` in `src/seed.c`), and the pool takes frames from
  all of memory, not only the first 1 GiB. `check-guest-machine-sizes`
  (workflow G2) starts 256 MiB to 6 GiB machines and runs the large
  launches on each. One program is still limited to 504 MiB until M5.
- **Lub's Eidolon unit changed one limit:** statics may run to the end
  of the program range; file bytes stay in the 4 MiB window (Lub branch
  `eidolon-m1-statics`). The ABI and admission pins move once the
  Eidolon pull requests merge.

On a 512 MiB Q35 machine the pool holds about 114,500 frames (447 MiB).

## M2 as built

- Each stored sandbox tracks anonymous reservations in two bits per
  virtual page: none, read-only, read/write or read/execute. File-backed
  pages, the startup stack, and mailboxes are still eager. An ordinary
  map creates an NX reservation and takes no data or leaf frames, even
  for a single 500 MiB interval. A zero-only ELF tail inherits its segment
  permissions, and a query can see its reservation before it is resident.
- On a permitted not-present user fault the boot core takes a zeroed
  page, plus its leaf page table if needed, as one allocation. A peer
  that faulted on the same page can retry after that mapping is installed.
  An unmapped address or a permission violation is still a processor
  fault. Exhaustion on a valid first touch ends the sandbox as
  `out-of-memory`; it does not end the console or peers.
- Map reservations, ELF tails, and extra thread stacks/mailboxes share
  the virtual budget. Data and leaf frames are charged only while backed.
  Stored launches no longer hold physical guarantees for the entire
  budget; the seed's broker, NVMe, codec and recovery reserves are not
  lent. The embedded Luau worker's mapping interface stays eager per
  map batch. Unmapping releases the reservation, backing and any now
  empty leaf; exit also clears untouched reservations.
- `check-guest-launch` and `check-native-smp-bringup` run the Q35
  checks with both NVMe sector sizes: 500 MiB sparsely touched, a
  300 MiB statics launch with only three resident data pages, post-unmap
  and NX faults, and the full frame baseline. A separate 256 MiB Q35
  case makes the pool exhaustion test finish before the guest CPU limit
  and verifies the console and a new launch still work. With an AP, two
  live reservations can exceed the physical pool while their touched
  pages coexist. Background scheduling does not idle-sleep after a
  successful backing fault, so large first-touch bursts can progress
  without skipping console input checks. The resident entry limit still
  applies to those faults, shown separately as `backing-faults` in
  `jobs`. The resident launch gate checks that rate and runs a console
  command midway through a burst.

## What M1 touches

- `guest/frame_pool.h`, `guest/frame_seed.c`: capacity and budgets.
- `guest/runtime.c`, `guest/runtime.h`: the range, page tables on demand,
  the lease record, `plan_image` for statics.
- `guest/launch.h`: the budget ceiling.
- Tests that state 5,120: `tests/check_frame_pool.c`,
  `tests/check_backing_spans.c`, `guest/frame_fixture.c`,
  `tools/check_guest_frame_pool.py`, and two patterns in
  `docs/release-register.json`.
- The [convergence plan](lub-convergence.md)'s platform limits and ABI
  pin, and Lub's Eidolon platform unit, which checks the image limit.
- The [launch contract](native-launch-contract.md)'s budgets.

## Risks

- **The range shadows physical memory from 1.5 GiB to 2 GiB** in a
  sandbox's own view. That is harmless in a 512 MiB machine. In a larger
  one, nothing the kernel touches while a sandbox's page tables are
  active may live there. M1 must check this at boot and refuse otherwise;
  M5 removes the problem.
- **Counts are tied together by compile-time checks** in `runtime.c` and
  `frame_pool.h`. They will fail the build until every one agrees, which
  is the point of them.
- **The descriptor table is one entry per frame.** At 512 MiB that is a
  few megabytes and acceptable. At server scale it is not; M5 changes it.
- **The file being changed is the one everyone changes.** Land M1 as a
  short series of small pull requests, each passing the gate.
- **Replay** ([plan](native-replay.md)) performs memory calls for real
  and forces their results. Demand backing in M2 adds an end that comes
  from outside the program; the replay plan already has that class.

## Decisions taken

Earnest, 7 December 2026:

1. **No fixed share.** A program gets the memory it needs, more as it
   needs it, and unused memory is taken back when something else needs
   it. The pool is all the machine's free memory (M1), charged when
   touched (M2) and reclaimed under pressure (M3).
2. **The ABI pin may move** for M1.
