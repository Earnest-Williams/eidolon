# Memory for programs: from 20 MiB to what the machine has

[What Eidolon is for](purpose.md#size) · [Launch contract](native-launch-contract.md) · [Lub convergence](lub-convergence.md) · [Review of 7 December 2026](review-2026-12-07.md)

**Status: plan.** Nothing here is implemented. Written by Claude on
7 December 2026 at Earnest's request, from the code at `82737dc`. Code
facts were read, not run.

## Goal

A program may use the memory the machine has, within the budget its
sandbox is given. In today's 512 MiB test machines that means hundreds of
megabytes, not 20. The same design must not stand in the way of the
[server-scale case](purpose.md#size) later.

Making things smaller is welcome too, so long as no feature, function or
comfort is lost. This plan removes limits that are only manners; it does
not ask anything to grow.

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
- The pool takes its frames from what the firmware reports, up to a
  configured share, in place of the fixed 5,120. Its descriptor table is
  sized for that share.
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
as out of memory. *Done when* a program maps 1 GiB, touches 1 MiB of it,
and is charged for 1 MiB; and the frozen Lub tests with 1 GiB statics
run on Eidolon.

**M3. Limits are settings (S).** The pool's share and each sandbox's
ceiling come from [settings that inherit](future-systems-plan.md#4-settings-that-inherit-m):
system, then sandbox, then launch. The defaults stay small, which keeps
the manners. *Done when* one image runs the gate with small defaults and
a 400 MiB launch with the setting raised.

**M4. Past one page directory (L).** Programs move out of the low
identity-mapped region into top-level slots of their own, 512 GiB each.
Large pages (2 MiB, then 1 GiB). Mapped pages recorded as ranges, not one
entry per page. Placement across sockets. Objects mapped from storage and
paged in. This is the server-scale case and the review's G9. It needs
its own design before work starts.

**Order:** M1, then M2 and M3 in either order, then M4.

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
  M4 removes the problem.
- **Counts are tied together by compile-time checks** in `runtime.c` and
  `frame_pool.h`. They will fail the build until every one agrees, which
  is the point of them.
- **The descriptor table is one entry per frame.** At 512 MiB that is a
  few megabytes and acceptable. At server scale it is not; M4 changes it.
- **The file being changed is the one everyone changes.** Land M1 as a
  short series of small pull requests, each passing the gate.
- **Replay** ([plan](native-replay.md)) performs memory calls for real
  and forces their results. Demand backing in M2 adds an end that comes
  from outside the program; the replay plan already has that class.

## Decisions for Earnest

1. The pool's default share of the machine in M1: all free memory but a
   fixed reserve, or a fraction?
2. May the ABI pin move for M1, since statics and the mappable range
   change what Lub's Eidolon platform must check?
