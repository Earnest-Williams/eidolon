# Lub in Eidolon: the integration contract

[Lub](https://github.com/Earnest-Williams/lub) · [Lub design](https://github.com/Earnest-Williams/lub/blob/main/docs/design.md) · [Future systems plan](future-systems-plan.md) · [Launch contract](native-launch-contract.md)

**Status: active alongside Eidolon.** The direction was agreed on
4 December 2026, after three external reviews, with Lub deferred. On
7 December 2026 Earnest recorded that Lub is active: Eidolon takes
precedence, narrowly, because Eidolon needs Lub as its shell, and working
on both lets more agents work without colliding
([purpose](purpose.md#lub)). Eidolon's features are still built first, in
C, and migrated afterwards. The [convergence plan](lub-convergence.md)'s
steps J0 to J8 are merged. J7 passes acceptance test 3a below with the
compiler run outside Eidolon, and J8 covers the compiler and handoff part
of tests 1 and 3a inside it.

[Lub](https://github.com/Earnest-Williams/lub) is a superset of Lua and
Luau with a typed systems tier and compile-time staging. The language, its
compiler, determinism and bootstrap rules live in the Lub repository. This
document is Eidolon's side: what Lub must do here, under what authority,
and how Eidolon accepts it.

## Goal

Near term:

> Eidolon can use Lub to build a successor for a named hardware profile
> from declared inputs, boot it as a trial, and either promote it on
> independently checked health or recover the confirmed OS and storage
> state. The compiler runs with scoped grants and finite budgets. Clang
> remains a supported build path.

Long term: Eidolon, the Lub compiler and the Lub language are enough to
build Eidolon. They are sufficient, not required: Clang and anything else
that can build Eidolon keep working. The test is that a named Lub-only
image profile, defined by its dependencies and build tools, boots and
passes the release gate alongside the Clang image.

The near-term goal comes first because it is what Eidolon is for: discover
the machine, build a better version of itself, try it, and recover when
wrong. [M22](history/generations-m22.md) composed successors from hardware
observations and rolled back after a failed health check;
[M24](history/native-xor-m24.md) emitted a scalar or AVX2 routine into the next
image's file bytes and rejected a wrong candidate. Lub extends those
experiments to compiling real components from source inside Eidolon.

## How Eidolon consumes Lub

- **A pinned input.** Eidolon vendors Lub as a pinned revision and hash,
  declared as a build input, the way it vendors Luau today.
- **A platform target.** Lub's Eidolon platform supplies Eidolon's native
  ABI and executable layout. Nothing Eidolon-specific enters the language.
- **Reproducibility.** Lub's determinism rules (declared inputs,
  deterministic staging, no address-dependent output) are what make the
  acceptance tests below reproducible.
- **Clean component boundaries.** Features built in C now are what a
  Lub-only image must later reimplement. Keeping components separated
  behind narrow interfaces is what lets them move one at a time.

## Authority

Building never carries the authority to install or promote.

- **The build job** reads a pinned source revision and declared inputs,
  runs staging within its time and memory budgets, and writes its output
  to a private workspace. It holds only those grants.
- **The controller** validates a candidate and admits it for trial. Only
  the controller publishes.
- **The boot selector** holds the confirmed image and state pair and
  decides promotion after independently checked health.
- No compiler can overwrite the recovery seed, change the selector, or
  certify its own output.

A trial *program* runs in a sandbox and never becomes active until the
controller moves its binding (below). A trial *kernel* runs with full
privilege, so no sandbox contains it. Kernel trials run against a
disposable or independently protected copy of storage until promoted.

### Who declares a trial healthy

A candidate never certifies itself. Self-reported health only catches a
candidate that hangs or fails its own checks; one that wrongly reports
success would be promoted. In [M22](history/generations-m22.md) the trial kernel
records its own health, which is enough to demonstrate recovery from a
hang or a failed check, and no more.

- **Trial programs:** the controller is the judge. The candidate runs in a
  sandbox and the controller checks its result against a reference it
  holds. The controller is not the candidate, so the check is
  independent.
- **Trial kernels, on Q35:** an independent test harness observes a
  checked operation and binds its verdict to the exact candidate image,
  storage revision and trial attempt, as [M36](history/eidolonfs-m36.md) binds
  exact OS and filesystem pairs. The confirmed pair stays outside the
  trial's write authority. Both a wrong result and a missing result are
  exercised.
- **Trial kernels, on real hardware:** a host harness is a judge only in
  tests, and nothing inside a machine is fully beyond a privileged trial's
  reach. Proposed default, to revisit when real-hardware trials are near:
  the confirmed kernel re-checks the trial's evidence after reboot, which
  catches honest mistakes (wrong, missing or corrupted results); defence
  against a deliberately lying kernel comes from outside the machine,
  through the [detachable boot seed](future-systems-plan.md#3-the-detachable-boot-seed-m-then-l).
  Acceptance test 3b does not settle this.

## The build job and handoff

A small executable may already fit today's working copy drafts (at most
eight edits of 4 KiB each), so the first smoke test can use a
controller-mediated handoff. What is missing is a bounded,
compiler-agnostic path from private build output to validated trial
execution, which works for Lub and for any other authorized compiler. The
handoff is about an immutable artifact:

1. The job is launched with read grants on a pinned source revision and
   declared inputs, a private output workspace sized for real artifacts,
   and budgets.
2. Before it exits, it **seals** its output and a manifest: artifact
   digests, the inputs used and the build log. An unsealed exit ends the
   workspace, as it does today; a sealed one survives the worker.
3. The controller retains the sealed artifact, checks its digest, and
   validates it (layout checks and an independent functional check where
   one is declared).
4. The controller launches **those exact bytes** for trial, then
   promotes, keeps or discards them.

**Trial views and bindings.** An active component is a binding from a
name to an artifact. A trial launches the candidate's sealed bytes while
the binding still points at the confirmed artifact. Promotion moves the
binding; rejection leaves it where it was. Nothing is rolled back, and
unrelated filesystem changes are untouched.

Emitting an executable never requires the compiler's sandbox to map
executable memory. This contract is also the first thing an agent can
drive through the agent interface.

## Acceptance tests, in Eidolon

Each is useful on its own. x86-64 on Q35 is the first target.

1. **ELF smoke test.** A small systems-tier program uses a fixed-layout
   struct, calls an Eidolon service through the native ABI, and returns a
   checked result through `run`. The compiler runs inside Eidolon's
   existing Luau shell for the recorded build. The seed and build inputs
   are recorded, and two builds produce byte-identical ELFs. (This follows
   Lub's own milestones 1 and 2: the compiler on Linux, then the Eidolon
   platform.)
2. **Native build job.** The handoff contract above, working for Lub and
   for another authorized compiler.
3. **A recoverable Lub-built component, on two CPU profiles.** The same
   starting image runs on two Q35 profiles, one exposing AVX2 and one
   masking it. Each observes its CPU, builds the right variant from
   declared inputs, reproduces it byte for byte, and passes an independent
   functional check. A deliberately wrong candidate is rejected, and a
   missing result is treated as a failure.
   - **3a, stored program (next):** the component is [M24](history/native-xor-m24.md)'s
     checked XOR workload, written as a Lub systems-tier program with
     scalar and AVX2 variants (default accepted 4 December 2026; a more
     meaningful component, such as a hash the filesystem uses, follows). The job seals the variant for its observed
     CPU; the controller validates it against reference vectors it holds,
     launches the sealed bytes for trial, and moves the component's
     binding only on success. A deliberately wrong build is rejected and
     the confirmed version still runs. All of this is in ring 3, with no
     reboot. It is reached through the smallest viable versions of tests
     1 and 2.
   - **3b, kernel image:** the component is in the boot image, tried
     through M22's trial pair against protected storage, judged by an
     independent harness bound to the exact candidate, storage revision
     and attempt. Recovery returns to the confirmed pair.
4. **Compiler fixed point on Eidolon.** Lub's bootstrap VM, carrying the
   compiler's bytecode, rebuilds the compiler on Eidolon to identical
   bytes, as Lub defines the fixed point. Diverse double-compiling is
   checked separately.
5. **A Lub-only image.** The release gate names a Lub-only image profile,
   defined by its dependencies, including the tools that build and
   package it: no C compiler, C++ compiler or prebuilt C objects. It uses
   the Lub VM, and the gate states which runtime behaviour it must pass.
   It boots and passes that gate. The kernel moves to the systems tier
   component by component along the way. The Clang image keeps its C
   components and upstream Luau for as long as they serve Eidolon.

The steps both repositories take towards test 3a, the tests they share,
and the exact executable layout and native calls a Lub program must use
are in the [convergence plan](lub-convergence.md).

## Related decisions

- POSIX semantics exist only inside personalities (Linux, and others),
  never in the native interface or the native C library.
- The native C library is ISO C over Eidolon's own calls, naming files
  only within granted directory handles. It serves personalities and
  foreign C code; it is not on the self-hosting path.
- Running a Linux compiler under the Linux personality is at most a
  stop-gap, not the self-hosting route.
