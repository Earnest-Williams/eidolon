# Deterministic replay of native programs: plan

[Launch contract (M107)](native-launch-contract.md) · [Processes, threads and core pools](native-processes-and-core-pools.md) · [Future systems plan](future-systems-plan.md) · [Lub convergence plan](lub-convergence.md)

**Status: plan.** Nothing here is implemented. Written on 7 December 2026
against `main` at `8d6c55f`; the code facts below were checked there.

## Goal

Record a stored native program's run, then replay it later so that it
behaves exactly as it did: the same output, the same staged edit, the
same exit status, the same fault at the same instruction. Replay serves
every result from the recording and never touches the world.

This makes every failed trial, timeout and fault debuggable after the
fact, on any machine with the same CPU profile, even after the files it
read have changed. It extends the project's use of interpreters as
differential oracles from compilers to whole program runs. It is also the
first half of tracing every byte on disk to the program that wrote it.

## Why it is nearly possible now

Since [M107](native-launch-contract.md), a stored program's contact with
the outside world is narrow:

- **Every input and effect is a native call:** `int $0x80` with the
  operation in `%rax`, arguments in `%rdi`, `%rsi` and `%rdx`, and data
  in the thread's mailbox. A Linux `syscall` faults the worker.
- **It starts in a fixed state:** all general registers zero except
  `%rsp` and `%rdi`, a start-up record built from the launch's arguments,
  freshly zeroed frames, and fixed addresses.
- **Its code cannot change.** Images are loaded with no page both
  writable and executable. Anonymous memory is always mapped writable and
  non-executable (`RW|NX` in `guest/runtime.c`), and `GU_VM_READONLY`
  accepts only pages that are already non-executable. So the only
  executable bytes a program ever has are its image's executable segments,
  fixed at admission.
- **Interrupts are invisible to it.** A single-threaded program cannot
  observe a timer interrupt or a context switch except through time,
  which it can only read through native calls or `rdtsc`.

So a single-threaded program's behaviour is a function of its image, its
start-up record, the results of its native calls, and a few instructions
that read the machine directly. Recording the call results and closing
those instructions is enough.

## Scope

- **In:** stored native programs started by `run` (M107) and the
  children they spawn, on x86-64.
- **First:** single-threaded programs. Threads follow in R8 and R9.
- **Out, for now:** the native Luau worker, Linux personality programs,
  resident services and anything that is not a stored launch. Each can be
  added later under the same rules.
- **Same CPU profile.** Replay is guaranteed on a machine with the same
  CPU profile as the recording (see [Sources](#sources-of-nondeterminism)).

## Sources of nondeterminism

### Native calls

Every native call available to a stored launch is classified. R0 checks
this table against the code and the launch contract.

| Calls (numbers) | Class | Recorded | During replay |
| --- | --- | --- | --- |
| `GU_LINE` (2), `GU_PASTE_LINE` (7), `GU_KEY` (10) | Input | Result and mailbox bytes written | Served from the log |
| `GU_CLOCK` (8), `GU_RANDOM` (9), `GU_BUDGET` (5) | Input | Result and mailbox bytes written | Served from the log |
| `GU_CAP_READ` (11), `GU_DIR_ENTRY` (20), `GU_DIR_OPEN` (21) | Input | Result and mailbox bytes written | Served from the log; files are never opened |
| `GU_OUTPUT` (3) | Effect | Bytes sent and the result (output can be refused by budget) | Bytes compared with the log, shown on the replay console, never sent to the original console |
| `GU_CAP_WRITE` (23), `GU_HANDOFF_APPEND` (24), `GU_HANDOFF_SEAL` (25), `GU_PUBLISH` (12) | Effect | Arguments, bytes and result | Compared with the log; nothing is staged, sealed or published |
| `GU_SPAWN` (13), `GU_CHILD_WAIT` (14), `GU_CHILD_END` (15), `GU_CHILD_CLOSE` (16) | Child tree | Result and mailbox bytes; each child has its own log (R6) | Served from the log; children are not started unless replayed too |
| `GU_VM_QUERY` (32), `GU_VM_MAP` (33), `GU_VM_UNMAP` (34), `GU_VM_READONLY` (35), `GU_VM_TLS` (36), `GU_VM_MAP_REQUIRED` (17) | Memory | Result (a map can be refused when the machine is short of frames) | Performed for real, then checked against the logged result |
| `GU_CAP_CLOSE` (22) | Bookkeeping | Result | Checked against the log |
| `GU_THREAD_START` (18), `GU_THREAD_EXIT` (19) | Threads | See [Threads](#threads) | See [Threads](#threads) |
| `GU_EXIT` (4) | End | Status | Checked against the log |
| `GU_SERVICE` (1), `GU_HEALTH_INIT` (6) | To confirm | R0 decides whether stored launches can reach them | Refused while recording until classified |

### Instructions that read the machine

| Instruction | Today | Plan |
| --- | --- | --- |
| `rdtsc`, `rdtscp` (cycle counter) | Allowed in ring 3: CR4's time-stamp-disable bit (TSD, bit 2) is not set | Set TSD so they fault, and emulate them in the kernel with a virtual counter (R1) |
| `rdpmc` (performance counters) | Faults unless CR4.PCE is set | Assert PCE is clear on every worker entry (R1) |
| `rdrand`, `rdseed` (hardware randomness), `rdpid` (which core) | Allowed in ring 3; cannot be trapped without virtualization hardware | Found at admission by a byte scan of executable segments (R2) |
| `cpuid` | Allowed; its results include per-core fields (APIC IDs) and differ between machines | CPUID faulting where the CPU supports it, otherwise pin and record (R7) |
| Approximate floating-point (`rcpps`, `rsqrtps` and similar), some x87 transcendentals | Results can differ between CPU vendors | Covered by requiring the same CPU profile; replay's divergence check reports it if not |
| `xgetbv` | Reads enabled state features | Deterministic for one configuration; the configuration is in the log's header |

### Ends that come from outside

A time-budget expiry, a console kill, or the sandbox being ended because
an application processor stopped responding can happen between any two
instructions. Without an instruction counter, replay reproduces such a
run up to its last native call, then reports "the original run was ended
from outside here, by *cause*". R10 makes this exact where precise
counters exist.

## Recording

- **How it starts.** `run --record` (name to settle in R3) records one
  launch. Recording is a launch option, not a relaxation: it adds no
  authority. Whether trials record by default is an open decision.
- **Where it hooks.** In the native-call dispatcher in
  `guest/guest_kernel.c`, after a call completes and before the thread
  resumes, including blocking calls when they finally complete.
- **What a call wrote.** Rather than instrument every call, the recorder
  compares the thread's mailbox frames before and after the call and logs
  the changed byte ranges, plus `%rax`. R0 verifies the invariant this
  relies on: for every call, the kernel changes a program's memory only
  through its mailbox and its registers. Any call that writes elsewhere is
  extended or refused while recording.
- **The header** records: the log format, the kernel revision, the image's
  SHA-256, the start-up record's bytes (including handle values), the
  launch's arguments and budgets, the CPU profile, CR4, XCR0, and the
  admission scan's classification.
- **Each entry** records: a sequence number, the thread, the operation and
  its three arguments, the result, the mailbox changes, and for effects
  the bytes the program offered. Emulated `rdtsc` readings are entries
  too, with the instruction address.
- **The end** records the cause (exit, fault with vector and address,
  timeout, kill, out of memory) and the status.
- **Budget.** The log lives in kernel-owned frames charged to the
  launching principal's account, with a size limit (default and maximum to
  settle in R3). If the limit is reached, recording stops, the log is
  marked partial at that entry, and the run continues unrecorded.
- **Sealing.** At the end, the log is sealed with a SHA-256 over its bytes,
  and the launch receipt names that digest.
- **Storage.** Boot-local first, in a bounded ring like the launch
  receipts. R5 stores logs durably through the normal draft and publish
  path.
- **Confidentiality.** A log holds everything the program read. Reading a
  log needs rights covering every grant the recorded launch held, or being
  the launch's owner. A log is never a way around a grant.

## Replay

- **How it starts.** `replay <log>`. Replay admits the image only if its
  SHA-256 matches the header, unless the caller explicitly asks to replay
  a *different* image against the log, which is how a fix is checked.
- **The world is the log.** The worker starts from the recorded start-up
  record. Each native call is checked against the next entry: same
  operation, same arguments, and for effects the same offered bytes. If it
  matches, the recorded mailbox changes and result are applied and the
  thread resumes. Nothing reaches storage, the console's input, the
  handoff or the controller.
- **Divergence.** At the first mismatch, replay stops and reports the
  entry, what was expected and what happened. A divergence means a leak
  this plan missed, a different image, or a different CPU profile. All
  three are worth knowing.
- **The end** is checked against the recorded cause and status.
- **Replay has its own time budget,** separate from the original's, since
  replay may run at a different speed. Recorded timing reaches the program
  only through the log.
- **Replay works without the original files,** because every byte read is
  in the log.
- **Later:** stepping to an entry, inspecting memory at that point, and
  post-mortem inspection without retaining the original sandbox. This is
  the [design backlog's](future-systems-plan.md#design-backlog)
  inspection item, made cheaper: a recording replaces keeping a dead
  sandbox's memory.

## Closing the leaks

### The cycle counter (R1)

Set CR4.TSD for user mode. `rdtsc` and `rdtscp` then raise a
general-protection fault in ring 3; the kernel keeps using them in ring 0.
The fault handler recognizes the two instructions at the faulting
address (`0F 31` and `0F 01 F9`), returns a **virtual counter**, advances
past the instruction and resumes. `rdtscp` also writes 0 to `%rcx`
(its processor field), so it no longer reveals the core.

The virtual counter is derived from the monotonic clock at a fixed nominal
rate, so it means the same on every machine. While recording, each
reading is a log entry; during replay it is served from the log.

Setting TSD affects every ring-3 program. The Linux personality catches
its programs' faults through its own path, so R1 must emulate `rdtsc`
before that path sees the fault, and test a personality program that
uses it.

### Hardware randomness and the core number (R2)

`rdrand`, `rdseed` and `rdpid` cannot be trapped in ring 3 without
virtualization hardware. Instead, the admission check scans each
executable segment's bytes at **every byte offset**, not only where a
disassembler would start an instruction, for:

- `0F C7` followed by a ModRM byte with `mod = 11` and `reg = 6` or `7`,
  which covers `rdrand`, `rdseed` and `rdpid`;
- `0F A2`, `cpuid`, for R7's classification.

Because a program's executable bytes are fixed at admission (see
[Why it is nearly possible now](#why-it-is-nearly-possible-now)), scanning
every offset cannot miss an instruction, even one hidden inside another.
It can produce false positives, where data in a code segment happens to
contain those bytes. The scan runs across the boundary between adjacent
executable segments too.

The result is a classification in the launch receipt, not a refusal:
ordinary runs are unaffected. Recording refuses a program classified as
using `rdrand`, `rdseed` or `rdpid`, with a named reason, unless the
caller accepts a recording that may diverge. Lub's compilers never emit
these instructions; randomness comes from `GU_RANDOM`.

### CPUID (R7)

`cpuid` is stable on one core of one machine, but some fields differ per
core (APIC IDs), and most differ between machines. Where the CPU supports
CPUID faulting, Eidolon makes `cpuid` fault in ring 3 and serves results
from a fixed CPU profile, recorded in the header. Which processors and
which QEMU configurations support CPUID faulting must be checked in R7.
Where it is unavailable, recording pins a single-threaded program to one
core, the header records the core and the CPU profile, and replay
requires both.

## Threads

Threads share memory, so the order of their memory accesses is an input
too. Recording call results is not enough.

**R8: cooperative recording.** While recording, all of a sandbox's
threads run on one core, one at a time, and switch only at native calls.
The log records which thread ran each entry. A new wait-and-wake native
call (a futex-like primitive the thread runtime does not have yet) makes
blocking visible, so locks built on it switch threads at known points.
A thread that runs to the end of its time slice without a native call
cannot be recorded exactly by this method; the log marks it and replay
reports it as needing precise preemption.

**R9: precise preemption.** Recording preempts threads with a timer as
usual, and logs each preemption point as a count of retired conditional
branches plus the instruction address and a register checksum, the
method the `rr` debugger uses. Replay programs the same counter to stop at
the same point. This needs performance counters that count retired
branches exactly. They are available on real hardware and under KVM; QEMU
under TCG, which Eidolon's CI uses, is not expected to provide them, so
R9 is tested on hardware or KVM and reported as unsupported elsewhere.
Counting accuracy on some AMD processors has needed workarounds in `rr`;
R9 checks the processors it targets.

Recording a threaded program serializes it on one core. That is fine for
debugging and trials; it is not meant for every production run.

## Milestones

Hours are for one experienced engineer, including tests.

**R0. Audit (S, 30–60 h).** Check the call table against the code and
the launch contract; decide `GU_SERVICE` and `GU_HEALTH_INIT`; confirm
that every call changes a program's memory only through its mailbox and
registers. *Done when* the table matches the code, and a test mode that
checksums every other mapped user page around each call finds no change
across a fixture using every call.

**R1. The cycle counter and performance counters (S, 30–60 h).** CR4.TSD
set; `rdtsc` and `rdtscp` emulated with the virtual counter; CR4.PCE
asserted clear. *Done when* a fixture's `rdtsc` and `rdtscp` readings come
from the kernel and increase, `rdpmc` faults, and a Linux personality
program that reads `rdtsc` still works.

**R2. Admission scan (S, 30–60 h).** The every-offset scan and its
classification in the launch receipt. *Done when* fixtures using each of
`rdrand`, `rdseed`, `rdpid` and `cpuid` are classified, including one with
the instruction hidden inside another instruction's bytes; a fixture with
the bytes only in constant data is a documented false positive; and no
clean fixture is flagged.

**R3. Recording, one thread (M, 80–150 h).** The option, the mailbox
comparison, the header, entries, end, budget, partial logs, sealing and
the boot-local ring. *Done when* a fixture using every input and effect
call produces a log matching an independently written expectation; the
log is charged to the right account; and a log that hits its limit is
marked partial at the right entry while the run carries on.

**R4. Replay, one thread (M, 100–200 h).** *Done when:*
- every R3 fixture replays with byte-identical output, staged edits and
  end;
- a fixture that faults replays to the same fault at the same address;
- a rebuilt image with one changed call diverges at that call, with a
  named report;
- replay changes nothing on disk (the volume is byte-identical
  afterwards), prompts nobody and publishes nothing;
- replay succeeds after the files the program read are changed or
  deleted;
- a timed-out run replays to its last call and reports the outside end.

**R5. Durable logs (S, 40–80 h).** Sealed logs stored through the draft
and publish path and linked from durable launch receipts. *Done when* a
log recorded before a cold reboot replays after it, and a principal
without the recorded launch's grants cannot read it.

**R6. Child trees (M, 60–120 h).** Each child its own log, the parent's
log naming its children's digests. *Done when* a parent with two children
replays as a tree and each member replays alone with its children's
results served from the log.

**R7. CPUID (M, 60–150 h).** CPUID faulting where available, with a
recorded profile; pinning and a recorded core otherwise. *Done when*
replay under a different Q35 CPU model either matches through faulting or
refuses with a named reason, and a two-core recording without faulting
pins and replays.

**R8. Threads, cooperative (M, 100–200 h).** The wait-and-wake call and
serialized recording. *Done when* a fixture with several threads and
locks built on wait-and-wake replays exactly across 1,000 seeded
recordings, and a fixture that spins without native calls is reported as
needing precise preemption.

**R9. Threads, precise preemption (L, 200–400 h).** *Done when* the
spinning fixture records and replays exactly on real hardware or KVM, and
TCG runs report that precise preemption is unsupported.

**R10. Exact outside ends (S, 40–80 h, after R9).** *Done when* a
timed-out or killed run replays to the exact instruction where it ended,
wherever R9's counters exist.

**Totals:** about **310–610 hours** for single-threaded replay with
durable logs (R0–R5), and **770–1,560** for everything.

**Order:** R0 → R1 and R2 together → R3 → R4 → R5 → R6. R7 can follow R4
at any point. R8 needs R4; R9 needs R8; R10 needs R9.

## Uses once it exists

- **Trials.** The convergence plan's trial steps (J4, J5) record every
  candidate. A failed trial ships with a log that reproduces it.
- **Oracles.** Recorded runs become test fixtures: a new kernel, compiler
  or Lub port must replay old logs without divergence.
- **Provenance.** With durable logs (R5) and durable launch receipts,
  every staged edit links to the exact program bytes, inputs and grants
  that produced it.
- **The discovery tool.** "Which run wrote this, and what did it read?"
  becomes a query over receipts and logs.

## Risks

- **A leak this plan missed.** Mitigation: the divergence check reports it
  at the first different call; R0's audit and R2's scan narrow the field.
- **False positives in the scan** refusing to record useful programs.
  Mitigation: classification, not refusal; an explicit "may diverge"
  option; compilers under Eidolon's control never emit the instructions.
- **Log size.** Programs that read large files produce large logs.
  Mitigation: the size limit and partial logs now; recording a file read
  as an object reference and digest instead of its bytes is an open
  decision.
- **Performance counters on target hardware** may be missing or
  inaccurate. Mitigation: R8 works without them; R9 checks each target
  processor.
- **Recording slows threaded programs** by serializing them. Mitigation:
  recording threaded programs is opt-in.

## Decisions for Earnest

1. **Trap `rdtsc` always, or only while recording?** Recommended: always.
   Every program then gets the same virtual counter, one timing channel
   closes, and the cost is a fault per reading.
2. **The virtual counter's rate:** a fixed nominal rate such as 1 GHz,
   derived from the monotonic clock?
3. **Programs using `rdrand`, `rdseed` or `rdpid`:** refuse to record them
   (recommended), or refuse to launch them at all?
4. **Record by default** for trials, for every launch, or only on request?
5. **Where durable logs live,** and whether their access rule (the
   recorded launch's grants, or its owner) is right.
6. **File reads in logs:** store the bytes (simple, larger), or an object
   reference and digest when the generation is retained (smaller, but
   replay then needs the generation)?
