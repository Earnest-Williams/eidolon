# Future systems plan

> **Status: plan, not delivered.** Nothing here describes current behaviour.
> For what exists, see [Project status](../PROJECT-STATUS.md) and the
> [roadmap](current-roadmap.md). Each item below becomes ordinary milestones
> with their own notes, tests and release-gate evidence. An item is not
> started because an earlier one's Q35 test is green; it is started when
> its dependencies are met and its open decisions are settled.

This plan began with thirteen systems that are not on the roadmap: self-hosting,
kernel update without a full reboot, a detachable boot seed, settings that
inherit, an interface for agents, keyboard input, a clock and timestamps,
multiprocessor support and an IOMMU, networking, real graphics output,
per-object encryption, backup and replication, and logging and crash dumps.
It also adds indexed metadata and live queries (section 14), live
connections, panes and desktops (section 15), a shared
lifecycle model (F3), what six historical operating systems contribute
([Influences](#influences-and-the-three-fabrics)), and a
[design backlog](#design-backlog) of ideas kept but not yet accepted.

## How to read each section

Every section has the same parts:

- **Goal:** what it is for.
- **Where it stands:** what the code has today, checked against the
  sources at the time of writing.
- **Approach:** the main design choices.
- **Milestones:** steps, each with the evidence that completes it.
- **Depends on:** what must exist first.
- **Risks:** what is likely to go wrong or be hard.
- **Decisions for Earnest:** choices that are the owner's to make.

Sizes are relative: **S** (one focused milestone), **M** (a few),
**L** (a sustained series), **XL** (a long programme).

Ideas carry one of three statuses:

- **Decided contract:** a rule implementations must follow. Changing it
  needs an explicit decision.
- **Accepted direction:** the architecture commits to supporting it, but
  the mechanism, wire format and timing are still open.
- **Backlog:** worth keeping, not yet accepted. See the
  [design backlog](#design-backlog).

Everything in the numbered sections and foundations is an accepted
direction unless marked as a decided contract.

Acceptance criteria must exercise failure, not just the happy path. A
milestone is complete only when its evidence shows what happens with
hostile or malformed input, when a component restarts mid-operation, and
when a resource disappears.

## Foundations the list implies

None of these is on the requested list, but several items cannot start
without them.

### F1. ACPI and interrupt routing (M)

The guest kernel programs the local APIC timer at the architectural
default address (`0xfee00000`). Since [M101](history/interrupts-settings-crash-m101.md)
the native images parse and validate the MADT (refusing malformed tables,
with host tests) and route ISA IRQ1 and IRQ4 through the I/O APIC, so the
keyboard and COM1 wake an idle `HLT`; they check that the MADT's local APIC
address matches the one in use. [M102](history/nvme-irq-hpet-crash-m102.md) adds the
HPET counter as a TSC cross-check. Its timer 0 can wake timed waits only
through a non-conflicting I/O APIC input. On the tested QEMU Q35 profiles
timer 0 is unrouted, so the local APIC timer wakes timed waits. M102 also
added NVMe MSI-X: completions wake the CPU, polling stays a setting and a
fallback, and the same workload writes identical bytes either way on both
sector sizes. MCFG-described PCIe extended configuration space is read on
Q35 when the chipset's enabled window agrees with the table
([ECAM](x64-pcie-ecam.md)). Multiprocessor start-up,
networking, USB input and efficient storage all need interrupts routed
properly.

- **Milestones:** parse and validate RSDP, XSDT, MADT, HPET and MCFG
  tables, with refusal on bad checksums or lengths; discover local APIC
  and I/O APIC addresses and IDs; route a legacy interrupt through the
  I/O APIC; enable MSI-X on NVMe, then show polled and interrupt-driven
  completion produce identical results, with a fallback to polling.
- **Evidence:** Q35 runs with and without MSI-X; malformed-table host
  tests; NVMe parity on both sector sizes.

### F2. Running programs: one native execution model (L)

[Process, thread and core-pool specification](native-processes-and-core-pools.md).

**Where it stands:** Compiled programs already run. Since M54
([note](history/native-executable-abi-m54.md)) the kernel has a native loader: it
validates an ELF program's whole layout before mapping anything, keeps code
and writable data apart, gives it a non-executable stack, and enters it in
ring 3. `guest/native_user.h` supplies its native calls: page mapping,
serial input and output, scoped storage and exit. Eidolon's Luau
interpreter is itself such a compiled program. What is missing is
generality:

- M107 loads a bounded static ELF from EidolonFS with explicit arguments,
  capabilities and finite budgets. It does not provide a general environment.
- A stored program with the `spawn` grant can start a bounded child
  (milestone 3, below). There is still no general process model, and the
  standing processes are fixed roles (the worker and the broker).
- The native call surface is too small for tools such as a compiler.
- No C library targets the native interface; ported code uses musl
  through the minimal Linux personality.

#### Principles

1. **All code runs natively.** A program's instructions execute directly
   on the CPU, at full speed, inside its sandbox. Nothing is interpreted
   or emulated except during an optional observed first run.
2. **All code is sandboxed,** trusted or not, with only the capabilities
   it is granted.
3. **A compatibility layer is part of the sandbox, not the kernel.** A
   program written for Linux or Windows gets a *personality*: unprivileged
   code in its own sandbox that provides the system interface it expects.
   M50 ([note](history/ring3-luau-personality-m50.md)) already works this way for
   Linux. Fast system calls are disabled, so a Linux system call raises an
   exception; the kernel hands that event to the personality in ring 3,
   which decodes the call, applies its policy and makes native requests
   for anything protected. The kernel never learns a Linux system-call
   number. A bug in a personality can harm only its own sandbox.
4. **The kernel knows one interface:** the native one. Each personality is
   an ordinary native program, so adding one adds no kernel code.
5. **A header is a claim, not an instruction.** It is checked against the
   file's content, and any contradiction means refusal.

Native means native to the CPU. Code built for another architecture, such
as Arm, cannot run directly on x86-64; it would need translating into
native code first, which is a separate decision below. Bytecode, such as
.NET assemblies or Luau, runs on its runtime, and the runtime is native
code in the same sandbox.

#### Identifying and checking a program

1. **Identify by content.** The format is recognised from the file's
   structure, never its name or extension: `rimworld.exe` is whatever its
   bytes say it is.
2. **Check the header against the bytes.** Pieces must not overlap; the
   entry point must land in code; imports must be resolvable; relocations
   must point inside the image; the code at the entry point must decode
   sensibly. Anything inconsistent is refused. This is stronger than
   trusting a header, and also stronger than ignoring one: the header
   carries facts (entry point, placement, relocations, imports) that
   cannot be recovered reliably from the code, so it is verified rather
   than discarded.
3. **Optionally observe a first run.** An unknown program can run first
   in an isolated emulator or restricted sandbox while Eidolon records
   what it does: which capabilities and imports it uses, and whether it
   stays inside the code its header declared. Observation checks the
   header's honesty and suggests a permission profile. It cannot prove a
   program safe, because programs can behave differently when they
   detect observation, and it is slow, so it is a policy choice per file
   or sandbox.

#### Scaffolds

A *scaffold* is what Eidolon learns about running a kind of program, so it
is not re-derived each time.

- **Format scaffolds** describe a family, such as "Windows x86-64
  program" or "static Linux program": how to recognise it, how to check
  it, how to lay it out in memory, and which personality its sandbox
  needs.
- **Program records** are keyed by a file's content hash: its checked
  layout, the scaffold that matched, the libraries it needs, and the
  capability profile observed or approved. An identical file skips
  analysis next time; changing one byte means analysing it again.
  Similarity only chooses which scaffold to try first; it never decides
  what is trusted.
- **New formats become scaffolds through trials,** like drivers: a new
  recogniser and checker must pass tests before Eidolon relies on it,
  using the same distinctions as the hardware work (found, matched, ran a
  checked operation, supported by default).

#### Hash stores

A hash store vouches for files by content hash: "this exact file is
RimWorld's launcher, from this publisher, and needs these capabilities".

- **A hash proves identity, not safety.** Safety depends on who vouches,
  so trusting a store is an opt-in setting (section 4): system-wide, per
  sandbox, or not at all. An agent's sandbox can trust less than yours.
- **A store proposes a capability profile; it never grants one.** Grants
  come from the user or a policy the user set. Because everything is
  sandboxed anyway, a wrong or compromised entry can cost at most
  skipped analysis and a suggestion the user can refuse.
- **Entries are signed,** the store's key is pinned, and an append-only
  public log of entries helps detect tampering. Entries can be revoked,
  and local copies refresh.
- **Privacy:** checking files against an online store reveals what you
  run, so download the whole set and check locally, or query by a short
  hash prefix.
- **A personal store** records "I have run this and trust it", is shared
  between your own machines, and is backed up with everything else
  (section 12).

#### Compartments, sealing and portable programs

- **Luau compartments.** Several Luau services belonging to *one
  principal* may share one hardware sandbox, each isolated by the language
  runtime and independently scheduled, stopped and restarted. Hardware
  isolation stays the boundary *between* principals: shared-address-space
  isolation is not a defence between parties who distrust each other,
  because speculative-execution attacks leak across it. Native code,
  foreign-function calls, generated code and DMA bypass language safety,
  so a compartment holding any of them is not language-isolated.
- **Sealed by default (decided contract).** A sandbox may not generate or
  load new code at run time unless granted. Dynamic code is a relaxation
  under settings (section 4): off by default and enabled per sandbox, as
  development sandboxes need. Fixed services such as the broker stay
  sealed.
- **Manifests and contracts.** A program declares the capabilities it
  needs; for files, this is its scaffold's capability profile. Services
  talk through typed, versioned message contracts with explicit states,
  checked at both ends. Contracts check shape; capabilities check
  authority. A well-typed request can still be unauthorised.
- **Portable programs.** A program can be kept in a portable form and
  translated into native code for whichever CPU runs it, with the native
  code a derived, cached artifact. WebAssembly is the leading candidate
  for the portable form: designed for portability and sandboxing, formally
  specified, and compilable ahead of time to native code, so it stays
  consistent with principle 1. Luau bytecode serves Luau. LLVM's
  intermediate representation is unsuitable because it is not stable
  between versions. The cache key is the canonical input, the translator
  and its version, the target and the settings: the same key as program
  records and reproducible builds. **Translation is not verification:**
  reproducibly translated code is still untrusted and still sandboxed. An
  arbitrary x86 executable is not portable; native code for another CPU
  still needs binary translation (a decision below).

#### Milestones

1. **Specification (M):** the native program interface (start-up
   capabilities, object handles instead of paths, budgets, spawning) and
   the personality interface it presents to compatibility layers. The
   start-up half is delivered in [M107](native-launch-contract.md);
   spawning and the personality interface remain.
2. **Loading from storage (M), delivered in [M106](native-static-elf-inspection.md)
   and [M107](native-launch-contract.md):** a static ELF program stored in
   EidolonFS, checked as above, runs with arguments and granted capabilities,
   and is refused everything else.
3. **Spawning (M), delivered in #44:** one program starts another in a new
   sandbox with a subset of its own capabilities, and the parent sees the
   child's exit. See [processes, threads and core pools](native-processes-and-core-pools.md).
4. **Native C library (M):** ISO C over the native interface, naming files
   only within granted directory handles, with no POSIX semantics. It
   serves personalities and foreign C code; self-hosting goes through
   [Lub](lub-design.md) instead.
5. **Linux personality (L):** M50's personality grows into binary
   compatibility for Linux programs. POSIX semantics (paths resolved
   within granted directories, descriptor tables, environment and
   arguments, refusals for anything without an honest mapping) exist only
   inside personalities, in a toolkit other personalities can reuse.
6. **Scaffolds and records (M):** format recognition, header
   cross-checks, and content-hash program records, with a corpus of
   malformed and contradictory files that must be refused.
7. **Hash stores (M):** a signed local store, opt-in by setting, that
   proposes but never grants capability profiles.
8. **Observed first run (L, optional):** recording an unknown program's
   behaviour in an isolated emulator or restricted sandbox.
9. **Luau compartments (M):** two compartments in one sandbox; a fault in
   one revokes only that one; neither can read the other's state; native
   code is refused inside a compartment.
10. **Sealing (S):** a sealed sandbox is refused when it tries to map new
    executable memory; with the relaxation granted, it succeeds.
11. **Portable programs (L):** a WebAssembly module is translated to native
    code, cached by key and run in a sandbox; a changed translator
    invalidates the cache; malformed and contradictory modules are refused.

**Depends on:** capability-based broker file operations (roadmap); CoW
working copies as sandboxes; settings (section 4) for store and observation
policy; entropy and signatures for stores.

**Risks:** The native interface drifting into "POSIX by accident" under
porting pressure; personalities exist so that it does not have to. The
size of the Windows interface: a Windows personality is a project on the
scale of Wine, so it is not on this plan.

**Decisions for Earnest:**

- Which personalities after Linux: is a Windows personality a goal?
- Is code for other CPU architectures in scope, through translation to
  native code?
- Is an observed first run mandatory for unknown files, optional, or set
  per sandbox?
- Which hash stores, if any, to trust beyond your personal one?
- Is WebAssembly the portable form?
- May Luau compartments be used at all, or should every service get its own
  hardware sandbox?

### F3. Lifecycle and continuity (M)

**Goal:** One model of what it means for something to become unavailable,
be replaced or resume, so that the agent interface, devices, networking,
queries and snapshots do not each invent their own.

**Where it stands:** The pieces exist, each solving this locally: broker
epochs make handles valid only within one broker incarnation (M90); reader
leases can go stale (`EFS_STALE`); receipts resolve uncertain commits (M91,
M93); recovery fences before answering; and the recovery quarantine
handles a damaged superblock or bank. Milestone 1 is delivered: the
[lifecycle states note](lifecycle-states.md) fixes the vocabulary and maps
these mechanisms onto it, host conformance tests drive the mappings
(including every cut point of a receipted commit), and commit receipts
report their operation state on the console (M100). Lineage and
restart-in-every-state tests remain.

Six kinds of continuity should share it:

| Continuity | What survives |
| --- | --- |
| Object | Renames, moves, content changes. |
| Namespace | Changes to the names a sandbox can see. |
| Authority | Sessions, delegation, revocation, reissue. |
| Transaction | Lost replies, broker replacement, recovery. |
| Execution | Pause, checkpoint, restart, state handoff. |
| Resource | Device disconnects, replacement, recovery. |

**Approach:** common states, with the exact vocabulary settled in milestone
1:

| Entity | States |
| --- | --- |
| Binding | Bound; dangling (its target is gone or unavailable). |
| Capability | Valid; revoked; stale (issued under an ended epoch, reissued only from a durable grant). |
| Service or device | Available; unavailable (may return); restarting; gone. |
| Operation | Pending; committed; failed; unknown. |

Rules:

- **Unavailability is explicit.** It is reported as an event or an error
  at a defined point, never as a hang or a failure at an arbitrary
  instruction.
- **Unknown is resolved by receipt, never by guessing.** A non-idempotent
  operation whose outcome is unknown is not retried without its receipt.
- **Nothing restored assumes continuity.** After a snapshot restore or a
  recovery, names are re-resolved, capabilities revalidated and devices
  reconnected.
- **Lost history starts a new lineage.** When recovery accepts a surviving
  generation, anything positioned in the old history (query cursors,
  in-flight positions) must resynchronise rather than treat the history as
  continuous.

The backlog's *tools and organs* distinction, by permanence and expected
availability, would become lifecycle classes here once written down.

**Milestones:**

1. **Vocabulary (S):** one document defining the states and transitions,
   mapped onto the existing epochs, leases, receipts and quarantine.
2. **Conformance (M):** existing subsystems report through the common
   states, with tests that drive every transition, including a restart in
   each state.
3. **Lineage (S), implemented in [M103](history/eidolonfs-lineage-m103.md):**
   detected loss rotates lineage on the next publication. Future indexed
   metadata, sandbox images and agent interfaces must carry lineage with
   generation and use scope tokens for retries.

**Depends on:** nothing to write the vocabulary; implementation follows
wave 0.

**Risks:** Growing into a framework. Keep it to vocabulary and rules.

## Dependency order

| Wave | Items | Why this order |
| --- | --- | --- |
| 0 (roadmap, in progress) | ~~Native entropy~~ (M98); capability-based broker file operations ([single-file grants](native-file-capabilities.md) landed); writable CoW working copies. | The roadmap's open gate. Working copies are the sandboxes several items assume. |
| 1 | F1 interrupts (MADT, I/O APIC and legacy routing in [M101](history/interrupts-settings-crash-m101.md); HPET and NVMe MSI-X in [M102](history/nvme-irq-hpet-crash-m102.md); MCFG and [ECAM](x64-pcie-ecam.md) on Q35); ~~F3 lifecycle vocabulary~~ ([states](lifecycle-states.md)); ~~**timestamps in receipts and logs**~~ (clocks in M98, on-disk timestamps in M99, receipts and logs in [M100](history/time-logs-console-m100.md)); ~~**logging**~~ (in-memory and persisted, M100); ~~**keyboard**~~ (PS/2, M100); ~~**graphics** phase 1~~ (framebuffer text console, M100). | Small, independent, and they make every later system debuggable and usable without a serial line. |
| 2 | **Live connections**, headless (section 15, milestones 1 to 4); **settings that inherit** (model and system store in M101; [named sandbox profiles](native-sandbox-settings.md)); **agent interface** v1 (local); ~~**crash dumps**~~ (M101); F2 execution model (~~loading from storage~~ in [M107](native-launch-contract.md); spawning, native libc); **multiprocessor**; **IOMMU** (QEMU). | Needs working copies, logging and a clock. Multiprocessor support needs F1. |
| 3 | **Networking**; **backup**; **encryption**; **kernel warm restart**; **boot seed** with signed pairs; **indexed metadata and live queries**; **text panes, desktops and saved graphs** (section 15, milestones 5 and 6). | Needs entropy, a clock, interrupts and the F2 execution model. Encryption and the seed share keys. |
| 4 | **Self-hosting**; graphics service and graphical wiring; connections across sandboxes and machines (section 15, milestones 7 and 8); real hardware (USB keyboard, AMD IOMMU, a real NIC); phone-held seed; live update with state handoff; per-sandbox images and branching. | The long programmes, built on everything above. |

The rest of this plan follows the requested order, not wave order.

## Influences and the three fabrics

Three evaluations of six historical operating systems (2026-11-30) reached
the same verdicts. Eidolon takes their mechanisms, not their assumptions.

| Influence | Taken | Not taken | Where |
| --- | --- | --- | --- |
| Plan 9 | Private namespaces per sandbox. | 9P in any form, native or as an adapter (decided 7 December 2026); a namespace as authority. | [Namespace design](eidolonfs-namespace-design.md); [the Eidolon protocol](eidolon-protocol.md). |
| BeOS / Haiku | Typed attributes, transactional indexes, live queries. | A database engine inside storage. | Section 14. |
| Exokernel / Nemesis | Protection separate from policy; personalities as library OSes; accountable budgets. | Decentralised durability (multiplexing the disk among file systems). | F2; section 5. |
| Singularity / Midori | Manifests; typed contracts; optional same-principal compartments. | Language safety as the only boundary; mandatory sealing of every process. | F2. |
| Genera / Smalltalk | Per-sandbox images, inspection, branching. | One system-wide mutable image. | Section 2; backlog. |
| IBM i | Identity independent of location; portable programs translated at install; unforgeable references (in software on x86). | One global address space; dependence on tagged hardware. | F2; namespace design; backlog. |

The three fabrics are a way to see how the sections fit, not new
subsystems:

- **Object fabric:** namespaces, capabilities, discovery, queries and
  object identity. The namespace design, sections 4, 14 and 15.
- **Execution fabric:** programs, personalities, compartments, budgets,
  translation and hardware. F1, F2, sections 1, 6, 8, 9 and 10.
- **Continuity fabric:** transactions, checkpoints, state handoff,
  inspection and recovery. F3, sections 2, 3, 11, 12 and 13.

**Mechanism is central; policy is replaceable (decided contract).** The
privileged side keeps resource allocation, capability enforcement, durable
publication, recovery and protection. Memory strategy, caching, scheduling
within budgets, personalities and application data abstractions are
replaceable. An agent may devise its own allocator; it may never devise
its own interpretation of whether a transaction committed.

---

## 1. Self-hosting (XL)

**Goal:** Eidolon, the [Lub](lub-design.md) compiler and the Lub language
are enough to build Eidolon. They are sufficient, not required: Clang and
anything else that can build Eidolon keep working. Building on other hosts
is not a goal; building in Eidolon is.

**Where it stands:** No compiler runs inside Eidolon. The build uses
clang, `lld-link`/`ld.lld` and Python image tools. Eidolon's own C and
assembly is about 24,000 lines; the Luau runtime it embeds is C++.

**Status: active alongside Eidolon** (7 December 2026; deferred before
that). Eidolon takes precedence, narrowly, and its features are still
built first, in C, and migrated afterwards. The language and toolchain are developed in the
separate, MIT-licensed [Lub repository](https://github.com/Earnest-Williams/lub);
Eidolon's side is the [integration contract](lub-design.md), and Eidolon
consumes Lub as a pinned input.

**Approach** (decided 4 December 2026; see the [Lub design](lub-design.md)):

- The near-term goal is the successor loop: Eidolon uses Lub to build a
  successor for a named hardware profile from declared inputs, boots it as
  a trial, and promotes it on independently checked health or recovers
  the confirmed OS and storage state. Building never carries the authority
  to install or promote.
- Lub is a superset of Lua and Luau with a typed systems tier and
  compile-time staging taken from Terra. The compiler's logic is ordinary
  Luau; its systems-tier output is machine code (ELF and PE/COFF, with its
  own assembler and linker).
- Builds are reproducible from declared inputs from the first milestone.
  Lub reaches a byte-identical fixed point and is checked by diverse
  double-compiling; its build of Eidolon need not match Clang's bytes.
- The kernel moves to the systems tier eventually, component by
  component. The C versions need not go away.
- A Linux compiler under the Linux personality is at most a stop-gap, not
  the route. No C compiler is ported for self-hosting.
- Full Lua compatibility, a JIT and replacing the embedded C++ Luau are
  off the critical path; each needs its own justification.

**Milestones:** the [Lub acceptance tests in Eidolon](lub-design.md#acceptance-tests-in-eidolon):

1. **ELF smoke test (M):** a reproducible systems-tier ELF, built inside
   Eidolon from recorded inputs, runs through `run`.
2. **Native build job (M):** a compiler-agnostic handoff from a budgeted
   build sandbox to the controller.
3. **Recoverable component (L):** on Q35 with and without AVX2, a
   Lub-built component is built from each profile's observation,
   reproduced, sealed and independently checked; a wrong candidate is
   rejected. First as a stored program judged by the controller (proposed:
   M24's XOR workload, promoted by moving a binding), then in the kernel
   image against protected storage, judged by an independent harness.
4. **Compiler fixed point (L):** a Lub-built VM carrying the compiler's
   bytecode rebuilds the compiler on Eidolon to identical bytes.
5. **Tool stage (M):** image construction runs without Python.
6. **Lub-only image (XL):** the release gate names a Lub-only image
   profile defined by its dependencies and build tools; it uses the Lub VM,
   boots and passes. The Clang image keeps upstream Luau as long as useful.

**Depends on:** F2; capability file operations; CoW working copies sized for
real artifacts; the M22 trial pair; protected storage for kernel trials.

**Risks:** Divergence from Luau; the size of the VM; the language work
crowding out the agent interface. Performance under TCG.

**Decisions for Earnest:**

- How Lub chooses a chunk's dialect when the extension is not enough.
- Which Lua and Luau conformance suites define "works".
- ~~The first recoverable component~~ Default accepted 4 December 2026:
  M24's XOR workload, checked against controller-held reference vectors,
  then a more meaningful component.
- ~~What judges a trial kernel on real hardware~~ Default accepted 4
  December 2026, to revisit when reached: the confirmed kernel re-checks
  after reboot; defence against a lying kernel comes from the detachable
  boot seed.

## 2. Kernel update without a full reboot (L)

**Goal:** Keep the baseline kernel resident so the system can be
snapshotted, brought down, updated (for example a driver) and restarted
without the firmware's power-on self-test; and software-managed sleep.

**Where it stands:** Nothing exists for warm restart or sleep. The kernel
receives a bounded handoff from the seed after firmware exit, and boot
trials already pair an exact OS image with a filesystem revision and roll
back after a failed trial. Drivers and EidolonFS live in the kernel.

**Approach:** Three steps, from simplest to hardest.

- **Warm restart.** The running kernel loads a new kernel image, quiesces
  devices (stop the broker and workers, fence EidolonFS, disable the NVMe
  controller), and jumps to the new kernel with a handoff it builds
  itself. Firmware cannot be re-entered after boot services exit, so the
  memory map, ACPI pointers and framebuffer details must be retained from
  the original boot. Durable state (generations, receipts) survives by
  design; volatile sessions restart.
- **Trial semantics.** A warm restart into a new kernel is a trial pair.
  If it fails health, the watchdog forces a full reboot, and the selector
  returns to the confirmed pair. Warm restart never bypasses the selector's
  rollback.
- **State handoff, later.** Carry selected live state (open sessions,
  broker epochs) across the restart. Replacing one driver without a kernel
  restart needs drivers outside the kernel, which the roadmap already
  defers.
- **Sleep.** Software-managed idle (quiesce, stop timers, halt) is
  feasible early. True suspend-to-RAM needs an ACPI AML interpreter for the
  DSDT `_S3` method; the reference ACPICA implementation or the smaller
  uACPI are candidates. That is a large import; defer it.
- **Per-sandbox images.** The unit of persistence is a sandbox, never the
  whole system. An image holds the sandbox's Luau state (code, heap, stack,
  REPL history), its handle table and subscriptions, plus provenance:
  source and runtime versions, the object generations it references, and
  external resources that need reconnecting. Three kinds of state are
  treated differently:

  | State | Treatment |
  | --- | --- |
  | Code, heap values, runtime metadata | Snapshot and restore. |
  | Persistent objects | Versioned independently; the image references versions. |
  | Devices, sockets, DMA | Reconnect, revalidate, or report unavailable (F3). |

  An image is a checkpoint of execution, not a replacement for a
  reproducible build. **Restoring never replays an external action**: an
  operation whose outcome may already have happened is resolved by its
  receipt. Modifying a live image taints it, so it cannot publish.
- **Branching.** Snapshot a sandbox and run an experimental branch
  alongside the original. Internal changes are free; external effects
  need explicit permission.

**Milestones:**

1. **Handoff from a running kernel (M):** the kernel can construct a
   valid handoff without firmware; host tests compare it with the seed's.
2. **Warm restart (M):** Q35 restarts into a different kernel build
   without firmware, remounts EidolonFS cleanly, and passes the native
   suite; the time saved is measured.
3. **Warm restart as a trial (M):** a failing new kernel falls back
   through watchdog and selector to the confirmed pair.
4. **Software idle (S):** a quiesced idle state with measured wake-up.
5. **State handoff (L):** named state survives a warm restart.
6. **Sandbox images (M):** a Luau sandbox is saved and restored across a
   warm restart; the restored session re-resolves names and reports
   unavailable resources; a write in flight at save time is resolved by
   receipt, never replayed.
7. **Branching (M):** two branches from one image run independently;
   publishing from a branch needs approval; a tainted branch cannot
   publish.

**Depends on:** F1 (to quiesce interrupt-driven devices); logging; boot
trial machinery; later, drivers moved out of the kernel.

**Risks:** Devices left in states a fresh kernel does not expect,
especially DMA in flight; this ties directly to the IOMMU. Memory the old
kernel used must be accounted for exactly.

**Decisions for Earnest:**

- Which live state is worth preserving across a restart, beyond durable
  storage?
- Is suspend-to-RAM a goal, given that it requires an AML interpreter?
- Should branching be available to agents, or only to you?

## 3. The detachable boot seed (M, then L)

**Goal:** A tiny, all-but-immutable seed, separate from the normal boot
drive, backed up in bootable form anywhere. A continuum from passive to
hardcore, up to a mode where the computer cannot boot without the seed.

**Where it stands:** The `trial-selector` EFI image is already a separate
program that owns the choice of OS image and filesystem state, with
durable attempt counting and rollback. Images and states are identified by
digests, but nothing is signed, and nothing ties a pair to a key.

**Approach:**

- **The seed** is the selector plus public verification keys and a
  recovery path. It is small enough to audit and rarely changes.
- **The boot drive** holds signed image and state pairs. The seed verifies
  each signature, for example Ed25519, before launching, and refuses
  anything unsigned or revoked.
- **Three modes:** (1) seed on the internal EFI system partition
  (passive); (2) seed on removable media, with copies kept anywhere;
  (3) seed held off the machine, so booting requires presenting it.
  With encryption (section 11), the seed can also hold or unlock the
  volume key, making a stolen disk useless without it.
- **The phone.** Most current Android phones expose files over MTP, not
  USB mass storage, and UEFI firmware cannot boot from MTP. Realistic
  phone options are: a mass-storage emulation app, which usually needs
  root; the phone acting as a security key over USB or NFC to unlock a
  seed on other media; or network boot from the phone, where firmware
  supports it. This needs a decision, below.

**Milestones:**

1. **Signed pairs (M):** the selector verifies signatures; tests cover
   tampered images, tampered state manifests, wrong keys and revocation.
2. **Removable seed (S):** Q35 boots with the seed on a separate virtual
   disk and refuses to boot with it absent in strict mode.
3. **Recovery (S):** a documented and tested route back after losing the
   seed: recovery codes or an escrowed backup seed.
4. **Key unlock (M, with section 11):** the seed supplies or unlocks the
   volume key.
5. **Phone mode (M):** whichever phone route is chosen, tested on real
   hardware.

**Depends on:** boot trials; entropy and a signature library; section 11
for key unlock.

**Risks:** Losing the only seed means losing the machine. Key management:
where the signing key lives and how updates get signed, which self-hosting
later changes.

**Decisions for Earnest:**

- Which phone route, if any: mass-storage emulation, phone as security
  key, or network boot?
- Where the signing key lives, and whether it may be on the build machine.
- In strict mode, should a missing seed refuse boot entirely, or boot a
  read-only recovery mode?

## 4. Settings that inherit (M)

**Goal:** Optional relaxations, such as re-evaluating code on every
keystroke, are switches that default to off, settable system-wide, per
sandbox and per document. Each level inherits from the one above and can
be overridden below.

**Where it stands:** [M101](history/interrupts-settings-crash-m101.md) delivers the
model of milestone 1 (typed keys with defaults and ranges, three levels,
nearest-explicit resolution, host tests) with a store for the system level
only, `/system/settings`, and milestone 3's audit: every change is a
fenced, published controller change recorded in the log with who made it.
The first keys are the keyboard layout and the log settings. Sandbox and
document levels wait for CoW working copies and per-object settings, and
changing a setting is not yet a separate capability. Other behaviour is
still fixed per build profile, and limits such as the broker's input
budgets (M62) are constants.

**Approach:**

- **Typed keys,** each with a declared default, which is always the safe or
  off value for relaxations, plus a range and a description.
- **Levels:** system, then sandbox (a CoW working copy; durably, a
  [home sandbox](sandbox-homes.md)), then document (an
  object, identified by its object ID so a rename keeps its settings). The
  effective value is the nearest explicit setting walking up from the
  document.
- **Stored as EidolonFS objects,** so settings are versioned, snapshotted
  and recoverable with everything else.
- **Changing a setting is a capability,** granted separately from reading
  one. Agents can read effective settings for what they work on, but not
  change them unless granted.
- **First users:** live re-evaluation, keyboard layout (section 6),
  time-zone display (section 7), agent run-code rights (section 5) and
  logging levels.

**Milestones:**

1. **Model and store (M):** keys, levels and resolution, with host tests
   for inheritance, overrides and defaults.
2. **First consumer (S):** one real setting, such as live re-evaluation,
   honoured at all three levels in a Q35 test.
3. **Audit (S):** every change is recorded in the log with who made it.

**Depends on:** CoW working copies (sandbox identity); object IDs (document
identity); logging.

**Risks:** The settings store growing into a general configuration
language. Settings that silently weaken safety.

**Decisions for Earnest:**

- Can a higher level lock a setting so lower levels cannot override it?
  Overridable-below is the stated rule; locking may still be wanted for
  security-relevant keys.
- Which relaxations should exist at all? One is decided (25 December 2026):
  whether an agent may start a graph that outlives it without asking, off
  by default and set per sandbox.

**Not a setting:** a sandbox's
[permission to ask](sandbox-homes.md#connections-the-one-standing-path) is a
grant to one named sandbox. It never inherits, so it must not be stored as
an inheriting relaxation.

## 5. An interface for agents (L)

**Goal:** Agents get headless access and the right to run code (rather than
live evaluation), within the system's capability and sandbox rules.

**No agent-only facility** ([purpose](purpose.md#purpose-architecture-and-deployment),
25 December 2026). Everything below is an interface for any principal: a
person at the console or an ordinary program can do the same things with no
agent or model present. Each milestone needs a test without one.

**Where it stands:** The foundations exist but are not an agent interface.
The restartable broker forwards checked operations; only the controller
publishes; receipts (M91, M93) record outcomes; and the broker enforces
per-input time and output budgets (M62). There is no agent identity, no
agent protocol and no way for an agent outside the machine to connect.

**Approach:**

- **Identity.** Each agent is a principal with its own grants, budgets and
  audit trail.
- **Authority** follows the namespace design: directory and object
  capabilities, explicit publication records, and resolution that never
  adds rights.
- **Work happens in a CoW working copy.** An agent's changes are a proposal
  until the controller publishes them. In the
  [home-sandbox design](sandbox-homes.md) the agent works in its own
  sandbox, and its results are inspected as phantoms and committed up or
  down. That is the existing
  "seal, then the controller commits" model, applied to agents, and the
  natural place for human approval.
- **Running code** is a granted right. Code runs as Luau first, then as
  native F2 programs in their own sandboxes, with CPU, memory, storage
  and output budgets.
- **The Eidolon protocol,** headless (no console lane), is the one
  interface for agents, sandboxes, host tools and other machines. Its
  design and build plan are in [the Eidolon protocol](eidolon-protocol.md)
  (decided 7 December 2026). Local rings come first; for agents on the
  host, such as a local model stack, virtio-vsock avoids needing full
  networking; then the network (section 9).
- **One way to ask for more.** A request for a wider grant, a larger budget
  or a longer life uses one bounded request mechanism, for people, programs
  and agents alike ([background](workspace-graph-plan.md#universal-authority-request-mechanism)).
  Until it exists, a person approves directly at the console and programs
  are refused.
- **Every action is recorded** with the agent's identity, extending
  receipts into an audit log.
- **No 9P (decided 7 December 2026).** The native interface is typed
  object and service operations, with receipts, cancellation and
  capability passing. Host tools use it directly, through a small client
  over virtio-vsock; there is no 9P adapter.
- **Contracts and manifests,** as in F2.
- **Resource policy.** The kernel enforces allocations and reservations;
  each sandbox picks its own policy inside them, such as latency first,
  throughput first or background only. Agents have accountable budgets for
  CPU, memory, storage I/O, network traffic and expensive broker
  operations.
- **Lending only with reclamation (decided contract).** Idle capacity may
  be lent beyond a sandbox's guarantee only for resources with a specified
  reclamation mechanism and deadline. For memory: cooperative release,
  then eviction, then termination of the borrower if the deadline passes.
  Resources that cannot be reclaimed predictably, such as DMA-pinned
  memory, are not lendable. The frame model's recovery reserve is never
  lent.
- **No escape through drivers (decided contract).** An agent may generate
  or choose driver policy, but device access stays bounded by memory
  protection, the IOMMU where present (section 8), interrupt ownership and
  revocation. Writing a driver never enlarges an agent's allocation or
  authority.

**Milestones:**

1. **Specification (M):** principals, grants, budgets, protocol messages
   and failure semantics, reviewed against the namespace design.
2. **Local agent (M):** an agent principal edits files in its working copy,
   runs code, and has a change published only after approval; tests cover
   refusal outside grants and budget exhaustion.
3. **Host channel (M):** an agent outside the VM drives the same protocol
   over virtio-vsock.
4. **Audit (S):** every agent action is queryable after reboot.
5. **Lending (M):** lent memory is reclaimed within its deadline when the
   owner needs it, through each stage up to terminating the borrower; the
   recovery reserve is never touched; DMA-pinned pages are never lent.
6. **Host file access (M):** a host tool lists and reads files in a
   granted directory over the Eidolon protocol; its writes become drafts
   that only the controller publishes; anything outside the grant is
   refused. This is milestone EP9 of [the Eidolon protocol](eidolon-protocol.md).

**Depends on:** capability broker operations and CoW working copies (wave 0);
settings; logging; a clock; F2 for running non-Luau code; F3 for
lifecycle; section 8 for the driver boundary on real hardware.

**Risks:** Approval fatigue if every change needs a human. Budgets that are
too coarse to stop a misbehaving agent.

**Decisions for Earnest:**

- What may an agent publish without human approval, if anything?
- Is lending worth its complexity, or should allocations stay fixed?
- Which agents and models you expect to connect first, and from where.

## 6. Keyboard input (M)

**Goal:** Type into Eidolon without a serial line.

**Where it stands:** Milestones 1 and 2 are delivered by
[M100](history/time-logs-console-m100.md) on Q35: the native images poll a PS/2
keyboard (full Set 1, Shift, Ctrl, Alt, extended keys) alongside the serial
line and feed the same line editor, with US and UK layouts. Since
[M101](history/interrupts-settings-crash-m101.md) the layout is a system setting,
IRQ1 is routed through the I/O APIC (polling remains the fallback), and
Luau programs can capture the keyboard and receive key events (milestone
3). Before M100 the native Luau images took input from
serial only (COM1). The separate M26 removable probe image ([note](history/native-shell-m26.md))
already has a minimal polled PS/2 driver. It checks the ACPI FADT for an
8042 controller, accepts only a controller firmware left enabled in
translated Set 1 mode, never reconfigures it, and reads an unshifted
alphabet plus Return, Backspace and Escape to drive a five-command probe
shell. The AArch64 experiment handles boot-protocol HID reports after xHCI
enumeration, and the x64 native console now does the same for one keyboard
on QEMU's xHCI ([USB boot keyboard](x64-usb-boot-keyboard.md)); real
controllers are not yet qualified. The console line
editor (PR #2) handles UTF-8, highlighting and editing for serial input.

**Approach:**

- **PS/2 first, starting from M26's driver.** QEMU Q35 provides an i8042
  controller, and many laptops still route their internal keyboard
  through one. Extend the driver to full Set 1 decoding (shift, control,
  alt, symbols, extended keys), interrupt-driven input, and the native
  Luau images, keeping its rule of refusing controller states it does not
  understand.
- **Key events, then text.** A layout table maps keys to characters. A UK
  layout matters here (`£`, and `"` and `@` swapped), chosen through
  settings (section 4). The result feeds the same line editor as serial,
  so editing rules stay identical.
- **Key events for Luau,** such as key down and up, for programs that want
  them; the console checkpoint already lists this as open.
- **USB next.** Port the AArch64 xHCI and boot-protocol HID work to x64,
  because most desktops have no PS/2 port.

**Milestones:**

1. **PS/2 in the native image (S), delivered in M100:** typed lines reach
   the line editor on Q35, matching serial behaviour, including symbols and
   shifted keys.
2. **Layouts (S), delivered in M100:** US and UK layouts, with `£` typed
   correctly; selected by a console command until settings exist.
3. **Key events for Luau (S), delivered in M101:** a test program receives
   key events, including while it computes.
4. **USB HID on x64 (M):** xHCI and a boot-protocol keyboard on Q35
   (delivered for QEMU's xHCI, [polled](x64-usb-boot-keyboard.md)), then on
   your machine.

**Depends on:** F1 for interrupt-driven input (polling works first);
settings for layouts; graphics phase 1 to see output without serial.

**Risks:** The variety of real USB controllers and keyboards; hubs and
composite devices are not covered by the existing USB work.

**Later, with panes (section 15):** keys go to the focused view only. The
desktop that arranges that view does not see them. The system's own
approval prompt needs a route from the keyboard that no program can capture
or imitate, for example a reserved key sequence.

**Decisions for Earnest:** Which layouts beyond UK and US, if any.

## 7. Clock and timestamps (M)

**Goal:** Real dates and times for files, receipts, logs and settings.

**Where it stands:** Milestone 1 is delivered by
[M98](history/native-time-entropy-m98.md). The kernel has two clocks:
- a monotonic clock from a PIT-calibrated TSC;
- a UTC wall clock read from the CMOS real-time clock with 64-bit dates.

Luau has `os.time`, `os.date` and `os.clock`. Package health checks get no
clock. Milestone 2 is delivered by [M99](history/eidolonfs-timestamps-m99.md):
EidolonFS records per-object created and modified times and per-generation
publication times behind feature bit `0x10`, including in the trial
kernels. Milestone 3 is delivered by [M100](history/time-logs-console-m100.md):
commit receipts record their staging time, and kernel log entries carry
monotonic and wall time. The wall clock cannot be corrected yet, and UEFI
time and CPUID frequency leaves are unused. The HPET counter cross-checks
TSC calibration (M102).

**Approach:**

- **Two clocks, kept separate.** A monotonic clock for durations and
  timeouts never goes backwards. A wall clock for dates can be corrected.
- **Sources:** UEFI `GetTime` before boot services exit, recorded in the
  handoff; the CMOS real-time clock afterwards; an invariant TSC (CPUID
  reports whether it is) or the HPET to advance between readings; and
  later, network time (section 9).
- **Everything stored in UTC.** Time zone and display format are settings.
- **Timestamps in EidolonFS** (created and modified per object, and
  publication time per generation) are a format change behind a new
  incompatible feature bit, like the namespace bits. Receipts and log
  entries get times too.
- **Never trust wall time for ordering or security.** Generations and
  receipt IDs stay the ordering source.

**Milestones:**

1. **Clocks (S), delivered in M98:** monotonic and wall time are available
   in the kernel and Luau. The test that wall-clock corrections never move
   the monotonic clock waits for a correction source (network time).
2. **Timestamps on disk (M), delivered in M99:** per-object and
   per-generation times behind a feature bit; older readers refuse such
   volumes; the inspector decodes them.
3. **Timestamps in receipts and logs (S), delivered in M100.**

**Depends on:** F1 for the HPET table; settings for time zone.

**Risks:** A wrong or reset real-time clock. Leap-second and time-zone
handling belong in display, never in storage.

**Decisions for Earnest:** ~~Whether files keep a full modification
history or only the latest times.~~ M99 stores only the latest times; the
history is in retained generations and pins, each with its publication
time.

## 8. Multiprocessor support and an IOMMU (L)

[Process, thread and core-pool specification](native-processes-and-core-pools.md).

**Goal:** Use more than one CPU, and stop devices from reaching memory they
were not granted.

**Where it stands:** The standard image still uses one virtual CPU. The opt-in
Q35 SMP image runs stored native sandboxes and sibling threads on APs under
dedicated or quota pools. The boot processor serializes filesystem, frame-pool
and receipt mutations; the APs do not call those services. Mapping changes
first stop the sandbox on all participating CPUs and confirm the non-global
guest mappings were detached. IOMMU DMA isolation is not part of this image:
DMA is still managed by quarantine and ownership (M87, M88).

**Approach, multiprocessor:**

- **Start-up:** discover processors from the MADT (F1); start each with
  INIT and startup interrupts; give each its own stack, GDT, TSS and
  per-CPU data.
- **Locking:** introduce locks one subsystem at a time, starting with the
  frame pool. Begin with each existing service pinned to one CPU, so
  concurrency is added deliberately, not everywhere at once.
- **TLB shootdown:** when mappings are revoked, invalidate every CPU's
  translations before reusing a frame. This is the gap the runtime docs
  already name.

**Approach, IOMMU:**

- **Intel VT-d in QEMU first** (DMAR table, `-device intel-iommu`), because
  QEMU emulates it well. **AMD-Vi** (IVRS table) is what your machine
  needs and follows.
- **Map DMA per device** to exactly the frames the device is granted.
  Revocation unmaps and flushes the IOMMU before frames are reused, which
  turns today's careful quarantine into a hardware-enforced boundary.

**Milestones:**

1. **Second CPU (M):** an application processor starts, runs a test task
   and reports back.
2. **Pinned services (M):** frame pool locking and a service on a second
   CPU, with the native suite passing on 1, 2 and 4 virtual CPUs.
3. **Shootdown (M):** revocation tests that prove no CPU keeps a stale
   mapping.
4. **VT-d (M):** NVMe works through the IOMMU, and a deliberate stray DMA
   is blocked and reported.
5. **AMD-Vi (M):** the same on your hardware.

**Depends on:** F1.

**Risks:** Concurrency bugs that tests miss; the fuzzing approach used on
EidolonFS should extend to concurrent operation. IOMMU setup varies by
firmware.

**Decisions for Earnest:** How many CPUs to target first, and whether any
service should stay single-threaded indefinitely for simplicity.

## 9. Networking (L)

**Goal:** Network access for agents, package fetching, backups and time.

**Where it stands:** No network driver, stack or transport exists on x64.
The design is [the Eidolon protocol](eidolon-protocol.md). A VirtIO
request builder exists in the AArch64 experiment, and x64 trial images use
VirtIO block, so VirtIO plumbing is not new.

**Approach:**

- **The protocol on top** is [the Eidolon protocol](eidolon-protocol.md):
  a Noise-authenticated reliable datagram transport over UDP inside the
  private network, working on a plain 1 GbE card, with RDMA as an upgrade
  and QUIC only at a boundary gateway (decided 7 December 2026). Its
  milestones EP6, EP7 and EP11 are this section's work.
- **virtio-net in QEMU first,** reusing the VirtIO groundwork.
- **The network stack runs in ring 3,** not the kernel, as an F2 program
  with a capability for the network device. It is Eidolon's own minimal
  stack: Ethernet, ARP, IPv4, UDP, DHCP and basic ICMP (protocol
  decision 12). lwIP is ported only if an outside service needs TCP, in
  its own sandbox.
- **Network access is a capability.** Nothing reaches the network unless
  granted, and agents get network rights separately from file rights.
- **TLS** needs a library and certificate roots, plus a clock (section 7)
  to check certificates.
- **A real card** comes after the virtual one. Protocol decision 17 chose
  an Intel i225 or i226 first and the desktop's Realtek RTL8125 later.
  That was settled before Earnest said real hardware will mostly be small
  boards ([purpose](purpose.md#other-machines)), so the order needs
  revisiting.

**Milestones:**

1. **virtio-net (M):** send and receive frames on Q35, interrupt-driven.
2. **Stack (M):** DHCP, then UDP datagrams between two Q35 machines, in
   ring 3 (the protocol's EP6).
3. **Capabilities (M):** a program without a network grant is refused.
4. **TLS and time (M):** a verified HTTPS fetch and network time. This
   needs TCP, which protocol decision 12 defers.
5. **Real card (M):** the protocol's EP11.

**Depends on:** F1; F2; entropy; clock.

**Risks:** Attack surface. Keep the stack out of the kernel, and keep
network rights narrow.

**Decisions for Earnest:** ~~Which network chip your machine has~~ (a
Realtek RTL8125; protocol decision 17), and what the first real use is
(agents, packages or backup).

## 10. Real graphics output (L)

**Goal:** A usable display, beyond the static test pattern.

**Where it stands:** Milestone 1 is delivered by
[M100](history/time-logs-console-m100.md) in Q35: the native images draw the serial
console on the GOP framebuffer in an 8×13 public-domain font covering ASCII
and Latin-1, with a placeholder box for anything else, and a screenshot test
reads the screen back cell by cell. The mapping code is shared with the
opt-in display probe, which still draws its static board. There is no
graphics service and no GPU driver.

**Approach:**

- **Phase 1, text console:** grow M26's approach into a full console:
  a built-in font covering at least printable ASCII, plus a placeholder
  for anything it cannot draw, with the same highlighting rules as the
  serial editor; then run the same console on screen as on serial. This
  makes keyboard plus screen a complete terminal. Wider Unicode coverage
  follows once names and input allow more than ASCII.
- **Phase 2, virtio-gpu in QEMU:** mode changes and damage-based updates.
- **Phase 3, a graphics service in ring 3:** clients draw into shared
  buffers that the service composes. This depends on the roadmap's
  shared-mapping rules. A Luau drawing interface follows. The service is
  not the desktop: it composes pixels, while a desktop is an ordinary
  program that arranges views it may be unable to read (section 15). Text
  panes come first and need neither this service nor a display.
- **Your 7900 XTX:** the GOP framebuffer works on it without a driver,
  which covers phases 1 and 3. A native driver is out of scope: the Linux
  driver for these GPUs is very large and loads proprietary firmware.

**Milestones:**

1. **Text console (M), delivered in M100:** the console and line editor on
   screen in Q35, with a screenshot test.
2. **virtio-gpu (M):** a resolution change and partial updates.
3. **Graphics service (L):** two clients drawing at once, isolated from
   each other.
4. **Real hardware (S):** the text console on your machine through GOP.

**Depends on:** keyboard (to be useful); shared-mapping rules (phase 3).

**Risks:** GOP gives a fixed mode with no acceleration, so performance
stays limited without a GPU driver.

**Decisions for Earnest:** Is a GOP-only display enough on real hardware
for the foreseeable future?

## 11. Encryption with a key per object (L)

**Goal:** Data at rest is unreadable without keys, and an object can be
genuinely erased on copy-on-write storage and SSDs, where overwriting
cannot be relied on.

**Where it stands:** There is no encryption. The namespace design records
that genuine erasure needs a key per object.

**Approach:**

- **Each object has its own data key.** Data keys are wrapped by a volume
  key. The volume key comes from a passphrase (through a slow key
  derivation such as Argon2id), the boot seed (section 3), or both.
- **Authenticated encryption,** for example ChaCha20-Poly1305, which needs
  no special CPU instructions, or AES-GCM where AES instructions exist. A
  small, audited library such as Monocypher is preferable to writing
  cryptography.
- **Erasing an object** means destroying its key. Old generations, pins and
  SSD remapping can keep stale copies of the wrapped key, so erasure must
  also rotate the volume key: re-wrap every live object key under a new
  volume key and destroy the old one. After that, stale copies are
  useless. The design must say plainly which retained generations are
  affected.
- **Content IDs and deduplication.** Deduplication across objects with
  different keys is not possible on ciphertext, so this interacts with
  content-addressed storage. It needs an explicit decision.

**Milestones:**

1. **Design (M):** key hierarchy, formats, erasure semantics, and the
   interaction with pins, generations and deduplication.
2. **Encrypted objects (L):** a new feature bit; contents encrypted per
   object; tampering detected; older readers refuse.
3. **Erasure (M):** an erased object is unreadable even from retained
   generations once the volume key rotates, with tests.
4. **Seed unlock (M, with section 3).**

**Depends on:** entropy; the namespace object model; boot seed for key
unlock.

**Risks:** Losing keys loses data. Getting the cryptography wrong; use
audited code and test vectors.

**Decisions for Earnest:**

- Passphrase, seed, or both to unlock?
- Whether to give up cross-object deduplication for encrypted data.

## 12. Backup and replication (M)

**Goal:** Copies of EidolonFS somewhere else, restorable with identities
intact.

**Where it stands:** Pins give consistent read-only views of a generation,
the inspector can export individual files, and `efs-recover` handles one
failure. There is no backup format, no incremental copy and no restore.

**Approach:**

- **A send stream:** a self-describing format carrying a pinned
  generation's object records, bindings and content, with digests
  throughout.
- **Incremental:** after the first full copy, send only content not already
  present, using content IDs.
- **Restore** preserves object IDs, so references and settings still work.
  Restoring beside an existing volume needs an explicit choice about ID
  clashes.
- **Destinations:** an image file through the host first, then removable
  media (which needs a USB storage driver on x64), then the network
  (section 9).
- **Encrypted streams** with section 11.
- **Remote objects stay explicit (decided contract).** An object's identity
  is independent of where it lives, but remote access never hides behind
  ordinary memory access. A remote copy is fetched, synchronised or
  restored by explicit operations that report failure; once a local version
  is mapped, the local mapping's rules apply. No plain load or store ever
  becomes a network operation.

**Milestones:**

1. **Full send and restore (M):** a pinned generation round-trips to an
   image, with the inspector confirming identical contents and IDs.
2. **Incremental (M):** a second send carries only changes.
3. **Verification (S):** a restored copy is checked end to end without
   trusting the sender.
4. **Replication (M):** a standby volume kept current on a schedule.

**Depends on:** pins; the namespace object model; a clock for schedules;
networking for remote copies.

**Risks:** Backups that are never test-restored. Restore must be tested as
often as backup.

**Decisions for Earnest:** Where backups should go first, and how often.

## 13. Logging and crash dumps (M)

**Goal:** Know what happened, including after a crash.

**Where it stands:** [M100](history/time-logs-console-m100.md) and
[M101](history/interrupts-settings-crash-m101.md) deliver milestones 1 to 3. The
native kernel keeps a 256-entry ring of status lines, each with subsystem,
level, sequence number, monotonic and wall time; the ring is the source, and
the serial line and screen are sinks filtered by the `log.console` setting.
`log save`, or autosave before reboot, appends to a bounded `/system/log`.
A kernel fault writes a crash dump (registers, saved stack pointer, recent log entries)
to a reserved raw EidolonFS area through the storage device directly, and
the next boot imports it to `/system/crash`. Since
[M102](history/nvme-irq-hpet-crash-m102.md) the dump is written through a dedicated
NVMe queue pair (resetting the controller onto private queues if needed),
so a fault inside the disk driver still leaves one, and it includes a
frame-ownership summary. The console commands `log`, `memory`,
`log saved` and `crash` and the host inspector cover part of milestone 4.

**Approach:**

- **A structured log:** a fixed-size in-memory ring of entries with
  subsystem, level, monotonic time and wall time (section 7), written by
  the kernel and services.
- **Persisted logs** with bounded retention, rotated like M93 receipts, so
  old entries are dropped atomically.
- **Crash dumps** must not depend on EidolonFS, which may be what failed.
  On a kernel fault or watchdog warning, a minimal polled NVMe write stores
  registers, the stack, recent log entries and a frame-ownership summary
  in a small reserved raw area. The next boot imports it into EidolonFS
  and clears the area.
- **Levels and per-subsystem verbosity** come from settings (section 4).

**Milestones:**

1. **Log ring (S), delivered in M100 and M101:** status lines are entries in
   a ring, and the serial line and screen are its consumers.
2. **Persisted logs (M), delivered in M100 on request and before reboot:**
   entries survive reboot with bounded retention.
3. **Crash dump (M), delivered in M101:** a deliberate kernel fault produces
   a dump that the next boot imports, on both NVMe sector sizes.
4. **Inspection (S):** a host tool and a Luau command read logs and dumps.

**Depends on:** a clock for wall time; a reserved disk area, which is a
format decision.

**Risks:** Logging in the failure path making failures worse. The crash
path must be as simple as possible.

**Decisions for Earnest:** ~~Reserve a raw disk area for crash dumps, or keep
everything inside EidolonFS and accept losing dumps when it is the
failure?~~ Decided: a reserved raw area (M101).

## 14. Indexed metadata and live queries (L)

**Goal:** Find objects by their properties instead of their paths, and be
told when results change. Agents especially benefit, for example
"everything tagged `finance` changed since yesterday", or a device catalog
that reports new devices.

**Where it stands:** Nothing exists. The namespace design defers tag
queries and keeps derived views out of durable bindings. EidolonFS keeps
only its two alternating roots plus pinned generations, so **no record of
individual changes between generations exists**.

**Approach:**

- **Typed attributes** on objects, stored as object metadata.
- **Authoritative indexes,** chosen per attribute, are updated in the same
  commit as the change they index, so they can never disagree with it.
- **Derived indexes** (semantic, vector, full text) may lag. Each states the
  generation it reflects, and none is authoritative.
- **Queries respect discovery authority** (namespace design, principle 6).
  Results are references resolved under the caller's own capabilities;
  where only discovery is granted, metadata is redacted.
- **Generations are not a change log.** A generation number says *when*,
  not *what changed*. Subscriptions need a bounded **change journal**:
  ordered records, written with each commit, of objects entering or
  leaving index entries, retained for a configured span.
- **Subscription contract:**
  1. A query returns its results as of a snapshot generation *G*, with a
     cursor.
  2. The subscriber then receives every change after *G*, in order.
  3. When the journal no longer covers a cursor, because the subscriber
     was slow or disconnected or retention was exhausted, the answer is
     `RESYNC_REQUIRED`, and the subscriber re-runs the query from a fresh
     snapshot. It is never silently given an incomplete history.
  4. Revoking discovery authority ends delivery for the affected results,
     with an explicit event.
  5. Recovery that starts a new lineage (F3) forces `RESYNC_REQUIRED`.
  6. Slow subscribers are bounded by retention; they never block commits.
- **Not a database engine.** Storage provides indexed objects and
  subscriptions. Relational and analytical engines are user-space
  services.

**Milestones:**

1. **Attributes and authoritative indexes (M):** an index is updated
   atomically with its commit; power faults at every point leave index and
   objects consistent, tested with the same fault injection as commits.
2. **Queries with discovery checks (M):** results never include objects
   outside discovery authority, including under adversarial queries.
3. **Change journal and cursors (M):** replay yields exactly the changes
   after *G*; retention is bounded; `RESYNC_REQUIRED` is returned when it
   is exceeded.
4. **Live subscriptions (M):** a subscriber disconnected across many
   commits either resumes exactly or is told to resynchronise, never
   silently missing a change; tests cover disconnection, revocation, and
   survivor acceptance during a subscription.
5. **Derived indexes (L, optional):** a lagging semantic index that
   advertises its generation.

**Depends on:** capability-based namespace operations (wave 0); F3; a
clock for time attributes.

**Risks:** Index maintenance cost on every commit; journal growth;
existence leaking through timing, which the namespace design already names
as an open side channel, or through result counts.

**Decisions for Earnest:**

- Which attributes are indexed by default?
- How much change history should the journal keep?
- Is the query interface a Luau API, or a small query language?

## 15. Live connections, panes and desktops (L)

**Goal:** Connect running programs to each other, watch and change those
connections while they run, and build any view of them, from a line of text
to a desktop.

The design is the [live connections plan](live-connections-plan.md). It is a
long-term direction, and the five demonstrations don't depend on it. Milestones 1 and 2 start when the
[workbench plan](workbench.md#proposed-sequence) is finished, W4 included
(Earnest, 26 December 2026). The later ones are not scheduled.
This section places it among the other plans. Where the two differ on the
design, that plan wins.

**Terms:** a *connection* is a standing link from one running job to
another. A *graph* is a set of connected jobs. A *view* shows something; a
*pane* is where a view is placed. A *desktop* is a program whose view
arranges other views, so it lives in a pane like anything else, and there
may be several or none. A *workspace* is the layer above all of these: a
user logs in once and may have several, each with its own base environment
and everything open in it. A *sandbox* here is a
[home sandbox](sandbox-homes.md), not the separate address space every
running program already has.

**Where it stands:** Nothing is built, and no two running programs can
exchange data directly. What exists to build on: child trees, threads and
background jobs ([processes](native-processes-and-core-pools.md)), grants
as handles, budgets, [kept jobs](native-launch-contract.md#kept-jobs), and
a text console on serial and screen.

**Decided by Earnest (25 December 2026):**

- Everything here works without an agent.
- Connections cross sandboxes only when opened from outside; asking from
  inside needs explicit [permission to ask](sandbox-homes.md#connections-the-one-standing-path).
- Loops are allowed from the first version and bounded by budgets.
- A graph that runs out of budget is suspended and reported where that is
  safe, kept for a limited time, then released.
- Every graph has an owner, and every chain of owners ends at a person.

**Decided by Earnest (26 December 2026):**

- [Workspaces](live-connections-plan.md#workspaces) sit between the login
  and the terminals or panes, and are
  [walled off](live-connections-plan.md#the-wall-between-workspaces) from
  each other. A [meta workspace](live-connections-plan.md#the-meta-workspace)
  above them sees them all and leaks nothing down. An agent let into it may
  look, but not act below until a separate switch allows it (27 December).
- [Every limit is a switch](live-connections-plan.md#authority-is-set-by-switches).
  An agent starts restricted, may be given full authority on day one, and
  may still be required to ask before acting.

**Milestones:** from the background document's
[suggested sequence](workspace-graph-plan.md#22-proposed-implementation-sequence),
with what each needs from elsewhere.

1. **Contract (S):** commands, limits, failure cases and tests for one
   connection, using the [protocol's message layer](eidolon-protocol.md#live-connections-between-programs)
   the [lifecycle vocabulary](lifecycle-states.md) and the
   [provenance and retention contract](provenance-retention.md#first-connection-contract-and-tests).
2. **One connection (M):** send, connect, disconnect and list between two
   ordinary jobs, with a [bounded copied buffer](live-connections-plan.md#local-transport-decided-28-december-2026).
   Only the person at the console opens connections until milestone 7.
   Carry restrictions through queues and delivery, keep bounded audit
   summaries and recheck reach when exposures or authority change.
3. **Several inputs and loops (M):** waiting on any of several inputs, a
   total budget for the graph, and a report when every job in a loop is
   waiting on another. The budget must exist before the first loop runs.
4. **Collectors (M):** several jobs into one view with a filter for each, and
   a Lub or Luau program transforming live data. An observer never slows what
   it watches.
5. **Text panes and a desktop (M):** views made of text cells, over serial
   or the screen. A desktop can place a view without reading it or seeing
   its keys. Needs a system-drawn approval prompt that no program can
   imitate (section 6).
6. **Saved graphs (M):** a definition holds no live authority; opening it
   checks every grant again. Extends kept jobs.
7. **Requests and crossing sandboxes (L):** the common request mechanism,
   permission to ask, and refusal to launch what a sandbox sent until it is
   committed down. Needs [home sandboxes](sandbox-homes.md). Protected
   values (a secret used without being shown) follow.
8. **Graphics and other machines (L):** pixel views on section 10's
   service, graphical wiring, and connections over the protocol's network
   milestones (EP7 and EP8).

Workspaces have no milestone yet. Leaving one and returning to it needs
milestone 5's panes; a base environment for each, and the wall between them,
need [home sandboxes](sandbox-homes.md).

Recording each delivery as an input would let one job in a graph be
[replayed](native-replay.md) alone. Replaying a whole graph waits for that
plan's child trees (R6) and threads.

**Depends on:** F2 (spawning, delivered); F3's vocabulary; the protocol's
schemas (EP1) for typed items, though not its rings; home sandboxes for
milestone 7. Lub's shell is not needed: a compiled Lub program can be a
node. Once it exists, its pipelines are one way to write connections.

**Risks:** Approval fatigue. Connections that are each harmless but
together let private data out, which is why milestone 2 records exposure
from the start. A second message format or a second store of the graph
growing beside the protocol and the live handles.

**Decisions for Earnest:**

- May permission to ask allow a connection for a set time or amount, or
  does every item need its own yes at first?

## Design backlog

**Status: backlog.** These are kept so they are not lost. None is accepted
until it is written up as a section above, and nothing may depend on one
until then.

- **Inspection (pause and inspect).** Designed in the Eidolon seed
  proposal discussion (2026-11-27); not yet in the repository.
  - Inspection is its own capability, read-only by default. A separate,
    stronger modify right taints the session so it cannot publish. Both
    are off by default, inheritable and lockable (section 4).
  - By default only a sandbox's owner may inspect it; others need an
    explicit grant; a hardened machine can lock inspection off, because a
    sandbox's memory holds everything it has read.
  - Pausing must stop the time budget running down, keep or revoke leases
    under the normal rules, let requests already sent complete with their
    replies held, and wait for DMA in flight to settle.
  - Two levels: language level, through Luau's host-side debug interface
    (stack, locals, upvalues, tables, breakpoints, stepping), and raw
    memory for native code.
  - Variations: inspect a copy-on-write snapshot instead of pausing the
    original; post-mortem retention of a revoked sandbox's memory under a
    retention budget.
  - Suggested order: post-mortem and language-level inspection first, live
    pausing next, inspecting a copy once copy-on-write exists. Natural
    homes: section 2 (images) and section 13 (crash dumps).
- **Deterministic replay.** Record a stored native program's run and
  replay it exactly, serving every input from the recording. Written up
  as a plan in [deterministic replay](native-replay.md) (7 December 2026,
  revision 2, decisions taken). It gives every stored launch one
  deterministic machine, recorded or not: `rdtsc` and `cpuid` are trapped
  and answered by the kernel, `rdrand` and its relatives are absent, and
  thread order is recorded. It also makes the inspection item above
  cheaper: a recording can replace retaining a dead sandbox's memory.
- **Tools and organs.** A lifecycle class for attached resources by
  permanence and expected availability, not by function: an organ is a
  persistent resource bound durably; a tool is attached temporarily, with
  explicit disconnection. Needs a written definition before anything
  relies on it; natural home F3.
- **BSD personality.** Mentioned in earlier discussions, not committed.
  It would follow the F2 personality model.
- **Hardware capabilities (CHERI-style).** Tagged, bounded pointers could
  strengthen enforcement on hardware that has them (today experimental
  Arm and RISC-V hardware, not x86). Memory capabilities and durable object capabilities stay
  distinct: a pointer can die with its allocation while the object
  survives.
- **Selective object mapping.** Map an immutable object version read-only,
  with writes going to a draft: IBM i's single-level store, narrowed.
  Needs the roadmap's shared-mapping rules. Remote residency stays
  explicit (section 12).
- **Four scaling proposals** from a comparison with the AI10M project
  (December 2026). Proposals only, checked against the code on
  26 December 2026:
  - *Runnable and deadline queues.* `process_tick` and `background_tick`
    scan every slot and track tried slots in a 32-bit mask. That is fine at
    today's 16 children and 8 background roots. Replace the scans when a
    limit is raised, and before any passes 32.
  - *Larger or batched broker reads.* A read returns at most 4 KiB
    (`EI_DATA`), so a 1 MiB file takes 256 requests. A batch would still
    check each item's capability. It matters for model weights and for
    building inside Eidolon.
  - *Cheap latent sandboxes.* Every sandbox slot holds its full execution
    state whether or not it runs. Keep identity and authority for a latent
    sandbox and lease the rest on activation, when
    [home sandboxes](sandbox-homes.md) are built.
  - *Count-based regression checks.* Emulated timings can't gate a change,
    but counts can: bytes per record, frames leased, wakeups per idle
    second, boundary crossings. Record timings as information.

---

## Decisions for Earnest, collected

1. **Running programs (F2):** whether a Windows personality is a goal
   (POSIX semantics stay inside personalities; decided 4 December 2026);
   code for other CPU architectures through translation; whether
   an observed first run is mandatory, optional or per sandbox; which hash
   stores to trust beyond your personal one.
2. **Self-hosting:** ~~Luau rebuilt or bundled; which C compiler; matching
   clang's bytes~~ Decided 4 December 2026: [Lub](lub-design.md) replaces
   the C++ Luau and no C compiler is ported; only Lub's own fixed point
   must be byte-identical. Open: dialect selection beyond file
   extensions, and which conformance suites define "works".
3. **Kernel update:** what live state to keep across a warm restart; is
   suspend-to-RAM (needing an AML interpreter) a goal?
4. **Boot seed:** which phone route; where the signing key lives; in strict
   mode, refuse boot or boot read-only without the seed?
5. **Settings:** may higher levels lock settings; which relaxations exist?
6. **Agents:** what may publish without human approval; which agents
   connect first, and from where?
7. **Keyboard:** layouts beyond UK and US.
8. ~~**Clock:** full timestamp history, or latest times only?~~ Latest
   times only (M99).
9. **Multiprocessor:** how many CPUs first; any services kept
   single-threaded?
10. **Networking:** ~~your machine's network chip~~ (protocol decision
    17); the first real use. The protocol's own
    [decisions](eidolon-protocol.md#decisions-still-open) are all settled.
11. **Graphics:** is GOP-only enough on real hardware?
12. **Encryption:** passphrase, seed or both; give up cross-object
    deduplication for encrypted data?
13. **Backup:** first destination and frequency.
14. ~~**Crash dumps:** a reserved raw area, or EidolonFS only?~~ A reserved
    raw area (M101).
15. **Compartments and portability (F2):** WebAssembly as the portable
    form; whether same-principal Luau compartments are allowed.
16. **Images (section 2):** branching for agents, or only for you?
17. **Agent resources (section 5):** lending with reclamation, or fixed
    allocations?
18. **Live queries (section 14):** attributes indexed by default; journal
    retention; a Luau API or a small query language.
19. **Backlog:** whether to formalise tools and organs, and whether to
    bring the inspection design into the repository as a section.
20. **Home sandboxes ([design](sandbox-homes.md)):** the four proposals
    awaiting a decision (tools lent inward, inner visibility, pinned
    phantoms, re-homing on move in) and its open questions.
21. **Live connections (section 15):** ~~when to start~~ (after the
    workbench plan, 26 December 2026); whether permission to ask may allow
    a set time or amount. The [local transport](live-connections-plan.md#local-transport-decided-28-december-2026)
    and [retention policy](provenance-retention.md) were settled on 28 December 2026.
