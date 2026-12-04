# Lub: a self-hosting language for Eidolon (design direction)

[Future systems plan](future-systems-plan.md) · [Processes, threads and core pools](native-processes-and-core-pools.md) · [Launch contract](native-launch-contract.md)

**Status: direction agreed with Earnest on 4 December 2026, revised after
three external reviews. Nothing here is implemented.** This records what Lub
is for, the decisions taken, and the acceptance tests in order, so later
specifications can be checked against it.

## Goal

Near term:

> Eidolon can use Lub to build a successor for a named hardware profile
> from declared inputs, boot it as a trial, and either promote it on
> independently checked health or recover the confirmed OS and storage
> state. The compiler runs with scoped grants and finite budgets. Clang
> remains a supported build path.

Long term: Eidolon, the Lub compiler and the Lub language are enough to
build Eidolon. They are sufficient, not required. Clang and anything else
that can build Eidolon keep working. The test is that a named Lub-only
image profile, defined by its dependencies and build tools, boots and
passes the release gate alongside the Clang image.

The near-term goal comes first because it is what Eidolon is for: discover
the machine, build a better version of itself, try it, and recover when
wrong. [M22](generations-m22.md) composed successors from hardware
observations and rolled back after a failed health check;
[M24](native-xor-m24.md) emitted a scalar or AVX2 routine into the next
image's file bytes and rejected a wrong candidate. Lub extends those
narrow experiments to compiling real components from source inside
Eidolon. A compiler fixed point proves one part of that loop, not the
loop.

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
success would be promoted. In [M22](generations-m22.md) the trial kernel
records its own health, which is enough to demonstrate recovery from a
hang or a failed check, and no more.

- **Trial programs:** the controller is the judge. The candidate runs in a
  sandbox and the controller checks its result against a reference it
  holds. The controller is not the candidate, so the check is
  independent.
- **Trial kernels, on Q35:** an independent test harness observes a
  checked operation and binds its verdict to the exact candidate image,
  storage revision and trial attempt, as [M36](eidolonfs-m36.md) binds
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

A small executable may already fit today's workspace drafts (at most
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

## The language

Lub (Lua, Lub) is a superset of Lua and of Luau. Lua code works. Luau code
works. Lub adds a typed systems tier and compile-time staging.

**Dialects by chunk.** A chunk's dialect is fixed by its file extension or
a header line: `.lub` is Lub, `.luau` is Luau, and `.lua` is Lua at a
version named by header or build setting. The version is named from the
start, so adding Lua 5.4 later never changes what an existing file means.

**Values across dialects.** Objects (tables, functions, coroutines and
strings) are shared by reference, keeping their identity. Lua 5.4 already
normalises a float key with an integral value to the integer key, so
shared tables behave identically in every dialect for every integer whose
magnitude is at most 2^53: within that range, numeric keys are the same
key in every dialect. That makes key identity shared; it does not make
table operations or iteration order identical across dialects. 2^53 is a
conservative limit on implicit conversion (some larger integers are
exactly representable, but none is converted implicitly). When Luau code
would observe an integer beyond it, as an argument, a return value, a key
from `pairs`, or an arithmetic operand, it raises an error instead of
rounding. Lossy conversion is available only through explicit functions.

**Compatibility is three separate promises.**

- *Source semantics:* promised for the supported dialect versions.
- *Libraries:* a capability-scoped profile. `io` and `os` are backed by
  grants; `debug` is limited; nothing grants ambient authority.
- *Embedding API:* the C `lua_*` API is not a goal. Eidolon is the host.

**Lua versions.** Lua 5.1 and Luau come first. Lua 5.4 (integers, bitwise
operators, `goto`, `<const>` and `<close>`) is an eventual target and must
justify itself when scheduled. The parts that are expensive to add later
are designed in from the start: an integer subtype in the value
representation, `goto` and labels in the compiler's block structure, and
to-be-closed variables on every scope exit (`return`, `break`, `goto`,
errors) and on coroutine close.

**Two tiers.**

- The **ordinary tier** is Lua and Luau as written today: dynamic, garbage
  collected, memory safe.
- The **systems tier** takes its central idea from Terra. It has static
  types whose annotations change meaning (unlike Luau, where types are
  erased): sized integers, floats, fixed-layout structs, pointers and
  memory views, explicit allocation and no garbage collection. Privileged
  instructions are intrinsics. Systems-tier code is compiled to machine
  code ahead of time.

**Staging.** Ordinary code runs at compile time and generates or
specialises systems-tier code: quotes, escapes and macros are ordinary
functions, as in Terra. This replaces templates and a preprocessor.
Compile-time code is part of the build toolchain, so it has declared
inputs, no clock, entropy or undeclared file access, and a time and memory
budget.

**Hardware selection is a build input,** not part of the language. A
profile chooses instruction sets and variants; the same source serves
every profile, and a later back end serves the same build and trial
process.

## The compiler

One front end, with outputs added as they are justified:

1. **Systems tier to machine code** for x86-64, emitting ELF for sandboxes
   and PE/COFF for the UEFI image, with its own assembler and linker. Each
   function's declarations are resolved and its staging expanded before
   it is emitted, which allows forward references, recursive types, layout
   checks and readable errors from generated code. The emitter stays small
   and direct; there is no "one pass" constraint.
2. **Ordinary tier to bytecode** for the VM.
3. **Later and off the critical path:** a JIT, then cached native code. See
   [deferred work](#deferred-work).

The compiler's logic is written in ordinary Luau. At first it runs on the
C++ Luau Eidolon embeds today. It is closed into a native executable by
compiling it to bytecode and packaging that bytecode with a VM built from
the systems tier. Running the compiler itself as native machine code is a
separate, later goal.

## Determinism

Reproducible builds are required from the first milestone.

- Inputs are pinned and declared: sources, the seed, and any tools used
  for assembly, linking and image construction.
- Output order never depends on memory addresses. Iterating tables keyed
  by tables or functions, whose order follows addresses, must not decide
  what is emitted.
- Compile-time code is deterministic as described under staging.

## Bootstrap

The claim for each stage names what actually runs and which tools and
prebuilt inputs it may use. "No C compiler or prebuilt C objects were used
to produce this executable" can be tested. "No C anywhere" cannot, while
the seed runs on C++ Luau.

- **Fixed point (repeatability):** the Lub-built toolchain rebuilds itself
  and the result is byte-identical.
- **Diverse double-compiling (correspondence):** a separately produced seed
  rebuilds the same source to the same bytes. Each claim names the two
  compilation stages (the seed compiling the compiler's source, then that
  result compiling the same source again), the exact binary compared, and
  how independent the second seed is. Nothing is claimed before those are
  specified.

Lub building Lub reproducibly is the requirement. Lub's build of Eidolon
does not have to match Clang's bytes.

## Acceptance tests, in order

Each is useful on its own. x86-64 on Q35 is the first target.

1. **ELF smoke test.** A small systems-tier program uses a fixed-layout
   struct, calls an Eidolon service through the native ABI, and returns a
   checked result through `run`. The compiler runs inside Eidolon's
   existing Luau shell for the recorded build. The seed and build inputs
   are recorded, and two builds produce byte-identical ELFs.
2. **Native build job.** The handoff contract above, working for Lub and
   for another authorized compiler.
3. **A recoverable Lub-built component, on two CPU profiles.** The same
   starting image runs on two Q35 profiles, one exposing AVX2 and one
   masking it. Each observes its CPU, builds the right variant from
   declared inputs, reproduces it byte for byte, and passes an independent
   functional check. A deliberately wrong candidate is rejected, and a
   missing result is treated as a failure.
   - **3a, stored program (next):** the component is [M24](native-xor-m24.md)'s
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
4. **Compiler fixed point.** The smallest VM that runs the compiler's own
   workload, built from the systems tier, carries the compiler's bytecode
   and rebuilds the compiler on Eidolon to identical bytes. This narrow
   bootstrap runtime is where the Lub VM first appears. Diverse
   double-compiling is checked separately, as defined above.
5. **A Lub-only image.** The release gate names a Lub-only image profile,
   defined by its dependencies, including the tools that build and
   package it: no C compiler, C++ compiler or prebuilt C objects. It uses
   the Lub VM, and the gate states which runtime behaviour it must pass.
   It boots and passes that gate. The kernel moves to the systems tier
   component by component along the way. The Clang image keeps its C
   components and upstream Luau for as long as they serve Eidolon.

## Deferred work

Each needs its own justification when scheduled, and none is needed for
the acceptance tests above.

- **Full Lua compatibility,** including Lua 5.4.
- **Retiring C++ Luau from the Clang image.** The Lub-only image needs the
  Lub VM; the Clang image does not. Replacing upstream Luau there needs
  the Lub VM to match upstream semantics and Eidolon's embedding: the
  package loader, health checks, budget and deadline hooks, the `fs` and
  `keyboard` libraries and the native ABI.
- **A JIT.** Dynamic code needs guards, interpreter fallback and
  coordination with the garbage collector, beyond reusing the emitter.
  Code is installed by the kernel read-and-execute in a code region, so
  no page is ever writable and executable at once, and only under an
  explicit sandbox relaxation.
- **Cached native code,** once validation, relocation and invalidation are
  defined.

Sealed, interpreter-only operation remains a supported configuration. F2
must also settle which source or bytecode an interpreter may load after
launch; sealing native code alone does not answer that.

## The kernel in the systems tier

The systems tier must not rule out what a kernel needs: fixed layouts,
physical memory access, interrupt entry, page tables, privileged
instructions and per-CPU state. Its first versions only have to serve the
acceptance tests.

## Related decisions

- POSIX semantics exist only inside personalities (Linux, and others),
  never in the native interface or the native C library.
- The native C library is ISO C over Eidolon's own calls, naming files
  only within granted directory handles. It serves personalities and
  foreign C code; it is not on the self-hosting path.
- Running a Linux compiler under the Linux personality is at most a
  stop-gap, not the self-hosting route.

## Risks

- **Divergence from Luau.** The systems tier has its own semantics and
  type rules. Upstream Luau's type checker (about 100,000 lines of C++) is
  not part of the compiler.
- **Size.** These are rough estimates, not commitments: compiler 15–25k
  lines, front end and bytecode compiler 10–15k, VM 20–30k. Luau's own
  native code generator is about 48k lines of C++; Eidolon's kernel is
  about 24k lines of C.
- **Crowding out the OS.** Each acceptance test above is gated by its
  deliverable, the successor loop comes before language completeness, and
  the agent interface stays on its own track.
