# Deterministic replay of native programs: plan (revision 2)

[Launch contract (M107)](native-launch-contract.md) · [Processes, threads and core pools](native-processes-and-core-pools.md) · [Discovery design](discovery-design.md) · [Future systems plan](future-systems-plan.md) · [Lub convergence plan](lub-convergence.md)

**Status: plan, revision 2, decisions taken. R0, R1 and R2 are done (20
December 2026), and R3 (21 December).** L7 closed F1 to F4 and F6; the
CPUID-faulting report, the invariant checker and the remaining audit
items followed (see [the machine contract](#the-machine-contract-r0) and
R0's entry under the milestones). R1 records a launch ([as
built](#recording-as-built)), R2 replays one thread ([as
built](#replay-as-built)), and R3 records and replays every gate case
([as built](#the-gate-as-built)). R4.1, the guard for images with at most
four starts and the virtual CPU profile, and R4.2, the profile as a
versioned contract, recording eligibility and the instruction inventory,
are built (23 December; [as built](#the-guard-as-built)). R4.3, CPUID
faulting with the guard as fallback, is **validated under KVM**
([as built](#cpuid-faulting-as-built)): `make validate-kvm` passed on 24
December 2026 on a GitHub runner (AMD EPYC 7763, nested KVM, workflow
`kvm-validation.yml`), both `host` and `Haswell`. Not yet passed on
Earnest's own host, and not validated on bare metal
([hardware testing](hardware-testing.md)). R4.4, page
stepping (general mediation without the four-start limit), is built with
the restrictions [as built](#page-stepping-as-built) states. R4.5 and everything from R5
on are not. Written on 7 December 2026; it replaces revision 1 of the
same date. Code facts were read at `main` `63fa409`, whose code is
identical to `8d6c55f`. When it was written nothing in it had been run on
Q35: every code fact came from reading the source, and R0 turns each one
into a test. The
[decisions](#decisions-taken) were settled the same day.

## What changed from revision 1

- **Closing leaks is no longer tied to recording.** Every stored launch
  runs on the same deterministic machine whether or not it is recorded.
- **Four leaks revision 1 missed are added:** data-segment selectors that
  pass from one sandbox to the next, `sgdt` revealing the core, control
  registers that differ between the boot core and the others, and `rdpru`
  on AMD. `rdtsc` is also an ungranted clock today.
- **Recording is generic.** One hook where a thread resumes, for every
  call number, instead of a per-call table. The dispatcher is not the
  single place calls complete; there are five.
- **Replay substitutes handlers only.** The mailbox transport, memory
  mapping and scheduling stay the real code. Memory maps are forced to the
  logged result, not compared with it.
- **"Scan and refuse" becomes "scan, trap and emulate."** The scan flags
  about a third of ordinary megabyte-sized programs falsely, and the
  repository's own C++ runtime contains the real instructions.
- **Replaying the test suite is a milestone,** placed straight after
  replay exists. It is the audit that keeps running.
- **Threads:** Lub programs replay preemption exactly on any machine,
  QEMU included, through compiler-inserted yield points. Performance
  counters are needed only for foreign threaded code, and come last.
- **Durable recordings follow the discovery design's rules** for
  execution identities and observation records, not a new access rule.

## Goal

Record a stored native program's run, then replay it so that it behaves
exactly as it did. Two guarantees, kept apart:

- **Exact replay.** Same image, same machine contract, same CPU profile.
  Every native call, every result, the registers at each call, and the end
  are identical. Replay touches nothing outside itself.
- **Comparison.** A different image (a fix, another compiler's output, a
  Lub port) is run against a recording. Only the effects and the end are
  compared. It is useful up to the first call that differs, and promises
  nothing after it.

## Rules

1. **One machine, recorded or not.** Recording observes. It never changes
   what a program can see or how it is scheduled, apart from the thread
   rule in R7. Otherwise a fault that disappears when recorded cannot be
   debugged, which is the case replay exists for.
2. **Record at the handler boundary, for every call number.** An entry is
   what the program presented and what the kernel gave back. No call needs
   its own recording code, and a call added later is recorded unchanged.
3. **Replay substitutes handlers, nothing else.** Trap entry, mailbox
   copy-in and copy-out, memory mapping and thread switching are the same
   code in both modes.
4. **In replay the log is the only authority** for results and ends.
   Replay has its own time budget; the original's budgets are not enforced
   a second time.
5. **Trap before refusing.** An instruction that reads the machine is
   trapped and answered deterministically. Refusal is for what cannot be
   trapped.
6. **The gate is the audit.** Every stored-program test is recorded and
   replayed; a divergence fails the gate.
7. **No format commitment.** A log names its format and kernel revision;
   replay refuses any other. No migration code, as
   [AGENTS.md](../AGENTS.md) requires. Until Earnest says otherwise,
   recordings are regenerated, not archived.

## What the code does today

**Holds, and replay relies on it:**

| Fact | Where |
| --- | --- |
| `int $0x80` is the only way in: `EFER.SCE` cleared, `SYSENTER_CS` zeroed | `platform` in `guest/kernel_platform.inc` |
| No page is writable and executable: the loader refuses such a segment; anonymous memory is `RW\|NX` | `plan_image` and `gu_rt_pages` in `guest/runtime.c` |
| `rdfsbase` faults in ring 3 (`FSGSBASE` clear); XSAVE is on with a fixed component set on every core (`XCR0` = x87, SSE and, where present, AVX) | `machine_boot` and `machine_apply` in `guest/kernel_platform.inc` (L7) |
| Each thread starts with a clean vector state, and its 15 general registers, XSAVE (or FXSAVE) image, data-segment selectors and FS base are saved per thread | `worker_begin` (`guest/kernel_worker_start.inc`), `process_thread_start` (`guest/kernel_process_threads.inc`); `guest/guest_enter.S` |
| The mailbox is a resident snapshot, copied in whole at a call and out whole when the thread resumes | `gu_rt_mail_copy` in `guest/runtime.c` |
| `GU_SERVICE` and `GU_HEALTH_INIT` are reachable from a launch and already deterministic (denied; zero) | `worker_step` in `guest/kernel_worker_dispatch.inc` |

**Does not hold yet:**

| # | Finding | Where |
| --- | --- | --- |
| F1 | **Closed (L7).** `rdtsc` and `rdtscp` ran in ring 3, so a launch without the `clock` grant could time itself. `CR4.TSD` is now set on every core and both are emulated: monotonic nanoseconds with the grant, the thread's count of readings without it. `rdpru` faults under TSD. | `counter_instruction` and `worker_step` in `guest/kernel_worker_dispatch.inc` |
| F2 | **Closed (L7).** Data-segment selectors were never saved or reset, so a selector one thread loaded was what the next thread on that core read back. Trap entry now saves `DS`, `ES`, `FS` and `GS` in the thread and `gu_resume` restores them (`GS` after `swapgs`). | `guest/guest_enter.S` |
| F3 | **Closed where the CPU has UMIP (L7).** Each application processor has its own GDT, so `sgdt` revealed the core. `CR4.UMIP` is now set on every core that offers it, and `sgdt`, `sidt`, `sldt`, `str` and `smsw` fault in ring 3. Without UMIP (Haswell, IvyBridge, Nehalem) they still run. | `machine_boot` in `guest/kernel_platform.inc` |
| F4 | **Closed (L7).** The boot core kept the firmware's CR0 and CR4 and the others built CR4 from reset. One target for the ring-3-visible bits of CR0, CR4, XCR0 and EFER is now applied on every core and read back; the boot core logs it (`EIDOLON_MACHINE_CONTRACT`), each application processor reports `EIDOLON_AP_CONTRACT`, and a core that does not match runs nothing (`core-contract`). | `machine_apply` in `guest/kernel_platform.inc`, `worker_ap_enter` in `guest/kernel_ap_execution.inc` |
| F5 | **Calls complete in five places.** The dispatcher; the application-processor fast path for `GU_CLOCK` and `GU_VM_QUERY`, which never reaches the dispatcher; child-wait completion; virtual line and key delivery; and key-wait expiry. All but the fast path meet at the copy-out on resume. The R0 invariant checker hooks the one place all five resume (`worker_enter`) and checks each kind. | `worker_ap_local` (`guest/kernel_ap_execution.inc`), `process_ready` (`guest/kernel_process_scheduler.inc`), `background_input` (`guest/kernel_background_commands.inc`), `worker_hardware_step` (`guest/kernel_worker_slice.inc`) |
| F6 | **Closed (L7).** `GU_THREAD_START` returned a system-wide serial, so its result depended on other sandboxes. It now counts within the sandbox. | `process_thread_start` in `guest/kernel_process_threads.inc` |
| F7 | Request and output budgets are enforced inside handlers. A replay that skips handlers must not enforce them. (Launch budgets are now per-period rates that make a launch wait rather than end; a replay is exempt from the wait.) | `worker_step` (`guest/kernel_worker_dispatch.inc`) and `worker_hardware_step` (`guest/kernel_worker_slice.inc`) |
| F8 | **Closed (R4.4).** The vendored C++ runtime contains real `rdrand` (1), `rdseed` (4) and `cpuid` (15) in `std::random_device`; `libgcc.a` has 13 `cpuid` and one `xgetbv`. Every start is now mediated whatever the count, in every CPU mode but `native`: by CPUID faulting, the debug registers or page stepping ([CPU modes](#cpu-modes)). | `vendor/native-cxx-gcc14/` |

`GU_VM_READONLY` and `GU_VM_TLS` are handled only on the Linux personality
path (`worker_step` in `guest/kernel_worker_dispatch.inc`); a stored launch gets zero from both.

## Sources of nondeterminism

### Native calls

Recording treats all calls alike (rule 2). Only replay needs classes, and
the default class is the safe one:

| Class | Calls | In replay |
| --- | --- | --- |
| **Served** (default, including unknown numbers) | Input, clock, random, budget, capability reads, directory calls, output, writes, handoff, publish, service, child calls | The handler does not run. Offered bytes are compared; the logged result and mailbox change are applied. |
| **Performed and forced** | `GU_VM_MAP`, `GU_VM_MAP_REQUIRED`, `GU_VM_UNMAP`, `GU_THREAD_START`, `GU_THREAD_EXIT` | If the log says refused, replay refuses without trying. If it says done, replay does it and returns the logged value. After memory M2 a map reserves virtual pages; physical backing arrives at first touch. If a successful action or earlier touch cannot be backed on the replay machine, that is a replay-environment failure, not a divergence. |
| **Performed and checked** | `GU_VM_QUERY`, `GU_EXIT` | Run for real and compared. |

### Instructions that read the machine

| Instruction | Closed by | On QEMU TCG |
| --- | --- | --- |
| `rdtsc`, `rdtscp` | `CR4.TSD`, then emulation with the virtual counter | Yes |
| `rdpru` (AMD) | `CR4.TSD` makes it `#UD` in ring 3 | Same, if offered |
| `rdpmc` | `CR4.PCE` clear | Yes: faults on every core (R0) |
| `sgdt`, `sidt`, `sldt`, `str`, `smsw` | `CR4.UMIP` where the CPU has it. Without it, a recording is pinned to one core and the header says so. | Yes, if the CPU model enables it |
| Segment-register loads | Selectors saved and restored per thread (F2) | Yes |
| `cpuid` | Answered from a virtual profile (R4): CPUID faulting where the CPU offers it (R4.3), otherwise the guard. | Guard: yes for images with at most four starts (R4.1; TCG at max, Haswell and Nehalem). Faulting: QEMU's TCG offers none on any profile the gates use (`max`, Haswell, Nehalem; R0, 20 December 2026), so the guard is the only route there. Each boot reports `cpuid_fault=` (offered) and `cpuid_trap=` (used) on the contract line. |
| `rdrand`, `rdseed`, `rdpid`, `xbegin` | Absent from the virtual profile, so correct programs never run them. The guard turns an attempt into an invalid-instruction end. | As the guard: yes, even where the CPU model has them (max) |
| `xgetbv` | Runs since L7 (J7 needs AVX). `XCR0` is the same fixed set on every core and part of the contract; XSAVE saves and restores every enabled component on every switch, so a thread's state never depends on another's. Since R4.2 the policy answers `xgetbv(0)` with the profile's XCR0 and ends the program on any other index, so `XINUSE` (`ecx=1`) is never read. | Yes |
| Approximate floating point, undefined flags, FXSAVE detail | The CPU profile | Profile differs from hardware |

**The CPU profile** is: vendor, family, model and stepping; the hypervisor
signature (so TCG, KVM and bare metal are three profiles); the virtual
CPUID table; and the ring-3 contract bits. Exact replay needs an equal
profile and refuses otherwise with a named reason. A run recorded under
TCG is not promised to replay on hardware.

### Ends that come from outside

A timeout, a console `end`, a parent ending a child, or `core-offline` can
land between any two instructions. Memory M2 also makes first-touch
`out-of-memory` a forced end: the faulting instruction has not retired,
and no page was installed, even if replay has space available. This is
not a `GU_VM_MAP` result and is distinct from a refused
`GU_VM_MAP_REQUIRED`. Record its fault address and access along with the
full register file of every thread. Replay uses the recorded end, not its
current memory pressure, and stops before retrying the instruction.
Unrecorded earlier exhaustion is a replay-environment failure. R9 makes
the stop exact.

## The machine contract (R0)

One function establishes ring 3's view on **every** core and asserts the
cores agree: `CR4.TSD` set, `PCE` clear, `UMIP` set where present,
`OSXSAVE` set where XSAVE is present with `XCR0` fixed (x87, SSE and AVX
where present), `FSGSBASE`, `PKE` and `CET` clear, `OSFXSR` and
`OSXMMEXCPT` set; `CR0.MP` and `NE` set, `AM`, `EM` and `TS` clear;
`EFER.NXE` set and `SCE` clear. The values go in every log header. L7
implemented this, with the selector, counter and thread-number items
below; `make check-guest-machine-contract` checks them on CPU profiles
with and without UMIP, XSAVE and AVX. The line also reports
`cpuid_fault=0`, `1` or `unknown`: AMD's `CpuidUserDis` from CPUID, and
Intel's `MSR_PLATFORM_INFO` bit 31, read only from Nehalem on and, under a
hypervisor, only under KVM or TCG (an MSR another hypervisor lacks would
be a ring-0 #GP). QEMU's TCG reports 0 on every profile the gates use.
The demand-paged native kernels then add `cpuid_trap=fault` where they
turned it on and `cpuid_trap=guard` where they did not (R4.3).

- **Selectors (F2).** `DS`, `ES`, `FS` and `GS` selectors join the saved
  thread state. They must be saved and restored, not reset: a reset on
  each return would let a program see every interrupt.
- **The virtual counter (F1).** `rdtsc` and `rdtscp` fault and are
  emulated; `rdtscp` returns zero in `%rcx`. With the `clock` grant the
  counter is the monotonic clock in nanoseconds, and each reading is a log
  entry. **Without the grant it is a count of readings,** a pure function
  of the program's own behaviour: no time leaks, and nothing needs
  logging. Two ring-3 readers exist in the tree and must keep working: the
  Luau seed fallback (`guest/native_luau_lib.c:79`) and the Linux
  personality's start-up cookie (`guest/personality_linux.c:129`).
- **The invariant checker.** A test mode that, around every call, checks
  that no register but `%rax` changed and no mapped user page outside the
  thread's mailbox changed. Run single-threaded over a fixture that uses
  every call, including the four deferred completions in F5.
  **Implemented (20 December 2026):** `guest/kernel_replay_check.inc`,
  built only into the test kernel `guest-native-replay-check`. Every
  resume of a ring-3 thread, on the boot processor or an application
  processor, passes one function, `worker_enter`; a thread that leaves
  on a call has its registers, vector state, selectors and FS base copied
  and its user pages digested, and its next resume compares them, however
  the call completed. The digest is a sum over nonzero pages of a hash of
  each page's address and bytes, so pages a map call adds and zero pages
  the kernel reclaims do not count as changes. It leaves out the main
  thread's mailbox, the secondary threads' region (their mailboxes and
  stacks) and the range a `GU_VM_UNMAP` names, and compares pages only
  while the sandbox has one thread. `make check-guest-replay-invariants`
  (workflow `r0-replay-invariants.yml`) plants three kernel bugs (a
  changed `%rbx`, user byte and `%xmm0`) and requires each to be reported,
  then runs a fixture making the 23 calls this kernel answers and resumes
  after, with each of the four later completions (a line and a key
  delivered to a job, a key wait that expires, a child that ends), at one
  and two virtual CPUs (74 fast-path calls checked on the application
  processor). Not covered: `GU_EXIT` and `GU_THREAD_EXIT`, which never
  resume; `GU_CAP_WRITE`, which needs a foreground launch this kernel
  does not offer; and the health, paste, model, tool, conversation and
  handoff calls, which live in other kernels. As a wider sweep, the whole
  `check_guest_launch.py` suite for `guest-native-smp-probe` was run once
  on this kernel: at 1 and 2 virtual CPUs to the end (2,243 and 2,817
  calls checked in one boot, none broken), and at 4 to its thread test
  (3,164 calls, none broken). Two of its timing assertions fail on this
  kernel (40 fast calls in one application-processor slice, and two
  threads seen running at once), because hashing the pages on every call
  slows each call; the first was skipped for that run, the second ended
  the 4-CPU run.
- **Per-sandbox thread serials (F6).** Not required for replay, but the
  system-wide serial is a small channel and is cheap to fix here.

## Recording (R1)

- **Where it hooks.** At the copy-out on resume
  (`worker_hardware_step` in `guest/kernel_worker_slice.inc`), which every completed call passes, and in
  `worker_ap_local`, which does its own copy. Each thread keeps one "open
  call" record from trap entry: the operation, the registers, and, for
  a call that copies the mailbox in, the mailbox as the program presented
  it.
- **An entry** holds: an order stamp shared by the whole process tree; the
  thread; the operation and its three arguments; a digest of the full
  register file and FXSAVE image at entry; a digest of the presented
  mailbox; the registers the kernel changed; the mailbox bytes the kernel
  changed, as ranges; and, for the known effect calls, the bytes offered.
  Emulated instructions are entries with their own operation numbers.
- **The header** holds: the log format and kernel revision; the image's
  SHA-256; the start-up record's bytes; arguments, grants and budgets; the
  CPU profile and machine contract; and the image's guard class (R4).
- **The end** holds the cause, the status, and every thread's registers
  and FXSAVE image. A processor fault adds the vector, error code and
  faulting address.
- **How it starts.** A setting that is off by default (decision 4), or
  a launch option (name to settle). It adds no authority.
- **Budget.** Kernel-owned frames charged to the launching principal. The
  request limit already bounds one input window at 16,384 calls of at most
  4 KiB, about 64 MiB; the log limit is a policy choice below that. At the
  limit, recording stops, the log is marked partial at that entry, and the
  run continues. By rule 1 that changes nothing the program can see.
- **Payloads are stored once.** Mailbox payloads are kept in a table keyed
  by digest, and entries refer to them. A program that reads the same
  block twice costs one copy.
- **Sealing and storage.** SHA-256 over the log; the launch receipt names
  the digest. Boot-local first, in a bounded ring like the launch
  receipts.

### Recording as built

`guest/kernel_record.inc`, in every kernel that runs stored launches,
written against the plan above. Where it differs:

- **The switch.** `replay.record` (system and sandbox profile, off by
  default), `replay.record_locked` (forces the system value and refuses
  `--record` against it), and the launch options `--record` and
  `--no-record`; `--no-record` always wins. The profile level applies
  where launches take `--profile` (restore-point kernels); that path is
  reasoned, not yet tested. `replay.log_bytes` bounds one log (64 KiB to
  16 MiB, default 1 MiB).
- **The hook** is `worker_enter`, the one function every ring-3 resume
  passes on any core, so the dispatcher, the fast path and every later
  completion are recorded by the same code. A thread leaving on a call
  or an emulated counter read opens a record; its next resume closes it
  as an entry. A call the launch ends inside (an exit, a refused or
  unassigned number) is the end record's *open call*.
- **Mailboxes are changes.** An entry stores what the program presented
  as changes against what the thread's previous entry left (zeros before
  its first), and what the kernel left as changes against what was
  presented. Each changed run is a payload stored once by digest. The
  replay-calls fixture's 81 entries take 13 KiB.
- **Register changes** are a mask over the trap frame and the new values.
  Entries also carry two digests of the thread state at entry, one of
  the registers (with FS base and selectors) and one of the vector state
  in canonical form, and a digest of the presented mailbox. A replay that
  differs says which, and prints its own registers.
- **The header** has the format (`EIDREC02`), the kernel revision (the
  commit, from `$(OUT)/kernel_revision.h`), the image's SHA-256, the
  mailbox size, the arguments, budgets, granted set and capability
  handles (the start-up record's contents), the CPU vendor, signature
  and hypervisor, the machine contract, CPUID faulting, the guard class
  (0 clean, 1 guarded, 2 overflow; R4) and the application processor
  named; then (R4.2) the virtual profile whole with its id, the guarantee
  (1 exact, 2 conditional), the mediation and the starts it covers.
- **The end** has the reason and its detail, the status, the page-fault
  address of a trap end, the open call if any, and the main thread's
  registers and vector state. Other threads'
  final state and child sandboxes are not recorded yet (R6, R7).
- **Storage.** Frames of a pool account of their own (owner 3,
  `recordings` in `memory`), at most a quarter of the pool and 64 MiB,
  reserving nothing. A recording never takes a program's frames; it can
  only take frames nobody holds, so on an exhausted machine the log, not
  the program, goes short. At its limit a log writes a partial mark and
  stops taking entries. Logs are sealed with SHA-256 and kept in a ring
  of eight; four can be written at once. `recordings` lists them, each
  launch receipt names its recording, `recording ID` prints one in
  hexadecimal, and `recording drop ID` discards one and gives its frames
  back (refused while a replay reads it). The recorder's image hash is not
  counted by the segment-read fixture. `tools/replay_log.py` decodes the format and rebuilds
  every mailbox; it was written from the format description, not from
  the recorder.
- **What the program can see.** Nothing changes in its registers,
  memory or results. Recording costs kernel time on each call, so a run
  near a wall-clock deadline can end sooner when recorded; this is the
  one way rule 1 is not exact.

`make check-guest-record` (workflow `r1-record.yml`) runs this on the
SMP-probe kernel at two virtual CPUs.

## Replay (R2)

- **How it starts.** `replay <log>` admits the image only if its SHA-256
  matches. `replay --image FILE <log>` is the comparison mode.
- **Each call.** The real trap path runs and copies the mailbox in. The
  replayer checks the operation, the arguments and both digests against
  the next entry, then acts by class (table above). Served calls apply the
  logged register and mailbox changes to the resident snapshot, and the
  real copy-out delivers them. This keeps the whole-mailbox overwrite on
  resume, which matters once threads share the address space.
- **Divergence** stops replay at the first mismatch and reports the entry,
  what was expected and what happened. Checking the register digest at
  every call finds a divergence at the call after it happens, not at the
  first changed output.
- **Ends inside handlers** (`output-limit`, `request-limit`, a required
  map refused, an input wait timing out) come from the end record, at the
  entry the log names.
- **Comparison mode** ignores register and mailbox digests and memory
  calls. It serves inputs in order and compares offered effect bytes and
  the end. Whoever may run it may already read the log; its output is as
  sensitive as the log.
- **Later:** stepping to an entry and inspecting memory there. This is the
  [design backlog's](future-systems-plan.md#design-backlog) post-mortem
  inspection without keeping the dead sandbox.

### Replay as built

`guest/kernel_replay.inc`. `replay ID` replays a recording kept in the
ring; `replay --image /work/PATH ID` is the comparison mode, and
`replay --memory BYTES ID` gives the replay a smaller environment.

- **Admission.** The log's format and kernel revision must be this
  kernel's (rule 7). Exact mode also needs the same CPU profile (vendor,
  signature, hypervisor and the machine contract) and an image whose
  SHA-256 matches the header; otherwise it is refused with a named reason.
- **Start.** The ordinary launch path runs with the header's arguments,
  granted set and capability handles. No granted file, directory or
  write target is opened: the calls that would use them are served. The
  program is told the original's time and memory; the replay runs under
  its own [operator limits](workbench.md#operator-limits)
  (`replay.time.maximum` and `launch.memory.maximum`, or a smaller
  explicit `--memory`). A replay is never recorded.
- **Each call** reaches `worker_step` through the real trap path. Exact
  mode checks the operation, the arguments, the thread-state digests (the
  registers, and the vector state, reported apart) and
  the presented mailbox's digest against the next entry, then acts by
  class (the table in [Native calls](#native-calls)). Served calls get the
  logged register changes and the logged mailbox changes, applied to the
  resident snapshot and delivered by the real copy-out. Forced calls
  refused in the log are refused without trying; done in the log, they
  run for real and get the logged result, and a failure there is the
  replay environment's. `GU_VM_QUERY` and `GU_EXIT` run for real and are
  compared. Counter reads are served from their entries.
- **Ends.** A call the original ended inside ends the replay with the
  logged reason, in the logged final state. An end from outside the
  program (`timeout`, `ended-by-console`, `storage-error`,
  `out-of-memory` at first touch, `core-offline`) stops the replay at the
  original's last logged call, and the report adds `end=outside`: every
  call up to the end is checked, the point of the end is not. R9 makes
  that exact. An end the program caused (a trap) must still be reached. At the end the reason, detail, status, page-fault
  address and the main thread's final registers and vector state are
  compared. A first-touch `out-of-memory` the original did not meet is
  reported as the environment, as is a partial log.
- **Reports.** `EIDOLON_REPLAY_DIVERGED` names the entry, what differed
  and, for an operation, both calls by name; `EIDOLON_REPLAY_ENVIRONMENT`
  names the machine's shortfall; `EIDOLON_REPLAY_END` gives the result
  (`matched`, `diverged` or `environment`) and the entries replayed.
- **Comparison mode** skips thread-state and mailbox digests, skips the
  original's memory calls and runs the new image's for real, serves
  inputs in order, and compares output bytes, the other calls' arguments,
  and the end's reason and status.
- **F7.** A replay renews the request and output budgets at every
  replayed call and never waits for a period. A managed launch's CPU
  budget is not renewed: it is the whole run's, not a per-input slice. A launch's rate waits
  (see [the launch contract](native-launch-contract.md)) change only its
  timing, and that is not recorded.
- **No receipt.** A replay is not a run for effect: it takes no launch
  receipt, and its end line says `replay=1` in place of `receipt=`.
- **One replay at a time**, on the boot processor. Threads and child
  trees replay in R6 and R7; until then a recording that started them is
  served, not re-created, and is not promised to match.

`make check-guest-replay` (workflow `r2-replay.yml`) runs on the
SMP-probe kernel at two virtual CPUs, and on `guest-native-source` for
the staged write.

## The gate (R3)

Every stored-program case in the Q35 launch gate, and every program J3's
batch runner stores, runs twice: recorded, then replayed. A divergence
fails the gate. It runs on 1, 2 and 4 virtual CPUs. One fixture reads a
source deliberately left open in a test build, and the gate must catch it;
that proves the detector works. From here on, a leak this plan missed
shows up as a red gate, not as a surprise during debugging.

### The gate as built

The Q35 launch gate uses `tools/replay_gate.py`
(`check_guest_launch.py --replay`). J3 checks replays in its own runner
(`check_guest_stored_batch.py --replay`; J3's own gate always passes it).
`make check-guest-replay-gate` runs the launch gate on
`guest-native-launch` and `guest-native-source` at one virtual CPU and
on the SMP-probe kernel at 1, 2 and 4, then J3 (workflow
`r3-replay-gate.yml`).

- **Every case that ends** is launched with `--record`, replayed in exact
  mode, and must report `result=matched` with as many entries as were
  recorded. Its log is then discarded with `recording drop ID`, which
  gives the frames back, so the gate's own frame and receipt accounting
  is unchanged. A case that ends with a draft is replayed once the draft
  is settled: no launch starts while a draft is held.
- **Not replayed yet**, and counted in the gate's report: launches
  granted `threads` or `spawn` (R6, R7), or marked `--no-record`.
  A partial log is dropped without replay and fails R3. R1 and R2 test
  deliberate truncation separately.
- **Known leaks** must diverge, and the gate fails when one stops
  diverging so that its entry can go. There are none now. The first,
  `which-cpu` under `--ap` or `--pool`, read `cpuid` leaf 1, whose local
  APIC ID differed between the application processor it ran on and the
  boot core that replays it; R4 answers it from the virtual profile, which
  names no core, and it replays exactly.
- **The deliberate leak.** Test builds (`EIDOLON_LAUNCH_TEST`) answer
  call 99 (`GU_TEST_LEAK`) with the time-stamp counter, and replay
  deliberately performs it again instead of serving it. The `leak`
  fixture prints the answer, and the gate requires its replay to
  diverge.
- Both leaks require an exact replay of the same recording. The first
  difference must be in the registers or mailbox at the output call
  (entry 23 for `which-cpu`, 24 for `leak`). A replay environment
  failure cannot satisfy either check.
- **Not covered:** J4 (S3 conformance) and J6 (Lub M1) run kernels built
  at a pinned Eidolon revision that predates recording; their programs
  join the gate when the pin moves past R3.

What the gate found, and what was fixed for it:

- the recorder's and replay's image hash read the image through the
  launch's own reader, so the segment-read fixture failed the hash
  instead of the load and the recorded launch ran normally (the fixture
  no longer counts those reads);
- replay renewed a managed launch's whole CPU budget down to one
  per-input slice, so a replay that worked for longer after its last call
  ran out (`timeout` after 3 s of a 60 s budget);
- a foreground launch on a kernel without application-processor
  execution had 1.44 s of CPU unless it read input, whatever its
  `--time`; the slice is now renewed until the deadline (see the
  [launch contract](native-launch-contract.md));
- replays took launch receipts, crowding the originals out of the ring;
- with recording, an AP slice can end one fast call sooner, so the
  launch gate's AP-local count is relaxed under the gate;
- on QEMU 10 (CI), now and then the register digest of a call differed:
  an interrupt just before an `int $0x80` left RF, the resume flag, set
  in the call's frame (`rflags` 0x10246 against 0x246). No instruction the
  program runs can read RF, so the digest and the end comparison leave it
  out. QEMU 8.2 does not show it;
- for the same reason of equal states hashing equal, the vector state is
  hashed in canonical form: FXSAVE and XSAVE leave bytes 416 to 511 and
  any component whose in-use bit is clear unwritten, so a save area can
  hold stale bytes. A clear component reads as its initial state, and the
  unwritten bytes and the header are zero. This one is reasoned from the
  instruction set; no run has shown it.

## The virtual CPU profile and the guard (R4)

**Why not scan and refuse.** The every-offset scan is sound: with code
fixed at admission it cannot miss an instruction. But it cannot tell an
instruction from bytes that look like one. Measured on 672 Linux x86-64
executables (407 MiB of code, a stand-in corpus, not Eidolon programs): of
the 20 with 1–4 MiB of code, the size of Eidolon's image cap, 9 had an
`rdrand`-family candidate and 7 of those contain no such instruction; 15
had a `cpuid` candidate, 8 of them falsely. Refusal would make "may
diverge" the normal case. And F8 shows a real C++ program trips it for
good reason.

**The scan stays, and classifies.** Each candidate is expanded into its
possible instruction starts: the candidate's first byte, and each earlier
byte for as long as those bytes are prefixes. The image is then one of:

- **clean**: no candidates. Exact against any program.
- **guarded**: every start is covered by an instruction breakpoint.
- **overflow**: more starts than the guard can cover. Recorded only if the
  caller accepts possible divergence, with the run pinned to one core.

**The guard.** The four debug registers hold instruction breakpoints at
the candidate starts. Ring 3 cannot read or write them. A breakpoint
fires before the instruction runs, and only if execution really begins
there, so bytes that are data, or the inside of another instruction, cost
nothing. On a hit the kernel acts:

- `cpuid`: answered from the virtual profile, then skipped.
- `rdrand`, `rdseed`, `rdpid`, `xbegin`: an invalid-instruction end. The
  virtual profile says the CPU lacks them, and a CPU that lacks them
  faults.

The first version covers images with at most four starts. In the same
corpus, 633 of 640 programs under 1 MiB and 14 of 20 between 1 and 4 MiB
had at most four candidates. The second version handles more by keeping candidate pages non-executable and loading a
page's starts into the debug registers when execution enters it.

**The virtual profile** is one fixed CPUID table for all stored launches:
no APIC or topology detail that differs by core, and no `rdrand`,
`rdseed`, `rdpid`, TSX, `rdpru`, wait-package or performance-counter bits.
Where the CPU offers CPUID faulting (Intel's, or AMD's `CpuidUserDis`), it
serves the same table without the guard, and every image is exact for
`cpuid`.

**What the guard does not promise.** A program can suppress a breakpoint
on purpose: a ring-3 `iretq` can set the resume flag for one instruction,
and the instruction after a load of `SS` may also escape (R4's first task
is to test both on TCG, KVM and hardware). Such a program gains no
authority. It can only make its own recording diverge, and replay reports
that. The header records `guarded`, never `clean`, so a reader knows which
guarantee a recording carries. Page stepping (R4.4) closes both escapes;
see [the review](#the-debug-register-guard-and-exactness).

**Future executable memory.** Any later call that makes memory executable
(a JIT for Lub is a design goal) must freeze the bytes, scan them and
register their starts at that moment. The rule is: every executable byte
was scanned while it could no longer change.

### The guard as built

R4.1, 23 December 2026, revised by R4.2 the same day. Code: `guard_page`
and `gu_rt_guard_read` in `guest/runtime.c` (the scan), `guard_load` and
`guard_unload` in `guest/kernel_replay_check.inc` (the debug-register
mechanism), `guest/kernel_instruction_policy.inc` (the policy) and
`guest/kernel_vcpu_profile.inc` (the profile). Gate: `make
check-guest-guard` (workflow `r4-guard.yml`: max, Haswell and Nehalem at
2 vCPUs).

R4.2 separates four things, so that each later mechanism (CPUID faulting
in R4.3, general mediation in R4.4) changes only its own layer; R4.3
changed the scan's input and added a mechanism, and nothing else:

| Layer | What it decides | Where |
| --- | --- | --- |
| Discovery | Which instruction starts an image contains, and its class | the scan |
| Policy | What each instruction is given: an answer, an invalid end, or a run | `ins_mediate` |
| Mechanism | How an instruction is made to stop before it runs | Chosen per launch by its CPU mode ([CPU modes](#cpu-modes)): CPUID faulting for `cpuid` where offered (R4.3); debug registers where they cover a whole page's starts (virtual mode only); page stepping for the rest, and for everything in exact mode, recordings and replays (R4.4) |
| Guarantee | What a recording of the run can promise | the recording header |

- **The scan** reads every byte of every executable page of a stored
  image, in load order, carrying the last bytes into the next page only
  when it follows in memory. It finds `cpuid`, `xgetbv`, `rdrand`,
  `rdseed`, `rdpid` and `xbegin`, and the prefix bytes that can start
  them. It runs twice over the same pinned bytes: from the file when the
  launch is admitted, for the `EIDOLON_LAUNCH_BEGIN ... guard=CLASS
  guard-starts=N` line and the recording header, and over the mapped
  pages, for the mechanism; children spawned from a stored program are
  scanned the same way. `tools/guard_scan.py` is the rule written again
  in Python, and the gate requires both to agree for every fixture. `N`
  stops at 5.
- **The debug-register mechanism** writes the starts to DR0–DR3 and
  enables them in DR7 on every resume of a guarded sandbox, on whichever
  core runs it, and clears DR7 and DR6 when it exits, so no other sandbox
  and no kernel code meets them. A debug exception with a breakpoint bit
  set in DR6 goes to the policy; anything the policy passes runs once with
  RF set. Single steps and `int1` end the program as before (now reported
  as vector 01). An answer is an instruction, not a call: it is neither
  counted against the call window nor written to a recording, because
  replay computes the same answer from the same profile.
- **What a program sees.** The launch fixture's `which-cpu` reads APIC
  ID 0 on every core, and tests that checked placement through it now
  read the kernel's `EIDOLON_NATIVE_AP_EXEC slot=NN` line, which marks a
  child's slices `child`.
- **Escapes, measured on TCG** (QEMU 8.2; CI repeats it on QEMU 10). A
  ring-3 `iretq` that sets RF does suppress the breakpoint on the next
  instruction: that `cpuid` runs natively. An instruction after a load of
  `SS` is still trapped on TCG, but the architecture allows a breakpoint
  there to be suppressed, so the guarantee assumes it can be. The gate
  pins both TCG results, so a change in QEMU shows up as a failure; they
  say nothing about KVM or hardware (see
  [native validation](#native-validation)).

### CPUID faulting as built

R4.3, 23 December 2026. Code: `machine_boot` and `machine_apply` in
`guest/kernel_platform.inc`, `ins_cpuid_stop` and `ins_mediate` in
`guest/kernel_instruction_policy.inc`, the `cpuid_stop` branch of
`worker_step`. Gate: `make check-guest-guard-both` (on TCG in CI, Haswell).

- **Turning it on.** Where `cpuid_fault=1` (Intel's
  `MSR_PLATFORM_INFO` bit 31; AMD's `CpuidUserDis` in CPUID), the
  demand-paged native kernels set `MSR_MISC_FEATURES_ENABLES` bit 0
  (Intel) or `HWCR` bit 35 (AMD) on the boot processor and on every
  application processor that runs a program, as part of the machine
  contract: written from the same target and read back, so a core that
  does not show it refuses work like any other contract mismatch. A
  build with `EIDOLON_CPUID_TRAP_GUARD` (image `guest-native-smp-guard`)
  leaves it off, so the guard carries `cpuid` even where it could fault.
- **What it covers.** Every ring-3 `cpuid`, wherever it is: in code the
  scan read, in code a program wrote, or after an RF `iretq` or a load
  of SS, since a fault cannot be suppressed the way a breakpoint can. So
  the scan leaves `cpuid` out of the starts (`gu_rt_cpuid_faults`;
  `tools/guard_scan.py --cpuid-faults`), and an image whose only such
  instructions are `cpuid` is clean, recorded with an exact guarantee.
  The guard fixture with five `cpuid`s, overflow for the guard, is the
  example. Ring-3 code outside a sandbox (the codec job, the broker)
  faults on `cpuid` too; none of it uses `cpuid`.
- **The path.** A #GP with error code 0 at a `cpuid` is marked when the
  thread stops (`ins_cpuid_stop`), before the recorder sees the stop, so
  it is not logged as a counter read; `worker_step` then gives it to the
  same policy as a breakpoint (`MECH_FAULT`), which answers it from the
  profile the launch runs under. As with the guard, an answer is an
  instruction, not a call, and is not written to a recording.
- **The header** sets mediation bit 2 when the run's machine had CPUID
  faulting on (bit 1: the image was guarded). Replay works out the class again on its own
  machine: an image that is overflow there is refused (`guard-overflow`).
  That cannot happen yet: recordings do not outlive a boot until R5, and
  one boot has one mechanism.
- **Which path ran.** `EIDOLON_LAUNCH_END` reports how many instructions
  each mechanism answered or ended (`mediated-guard=`, `mediated-fault=`),
  and the gate requires the expected one and only it: the guard under
  TCG, the fault where `cpuid_trap=fault`.
- **Kinds.** `cpuid_fault_via=misc-features` (`MSR_MISC_FEATURES_ENABLES`)
  or `hwcr` (`CpuidUserDis`). Under KVM the first is used for any guest
  vendor, since KVM emulates it for all ([hardware
  testing](hardware-testing.md#kvm-validation-on-the-amd-machine)).
- **What has run.** Under TCG only the fallback: both kernels use the
  guard there, and `--both` requires them to give the same profile id and
  the same answers. Under KVM (24 December 2026, GitHub runner, AMD EPYC
  7763, nested) the faulting path ran and `--require-fault` passed: both
  kernels give the same profile id and answers, and `cpuid.elf` was
  answered by faulting (`mediated-fault=10`). **Status: validated under
  KVM; bare metal not run.**

### Page stepping as built

R4.4, 23 December 2026. Code: `guard_add`, `guard_candidate` and the end
of `prepare_image` in `guest/runtime.c` (which pages are stepped);
`gu_rt_step_*` and `gu_rt_user_bytes` there; `step_before`, `step_after`
and `step_service` in `guest/kernel_instruction_policy.inc`; the loop in
`worker_enter` (`guest/kernel_replay_check.inc`); the one-thread rule in
`worker_hardware_step`. Gate: `make check-guest-guard`; fixture
`guard-step.elf` (`GUARD_SET` 7).

No executable byte is ever changed. Stepping uses the page tables and
the trap flag.

- **Which pages.** The scan marks every page that holds a start, and the
  page holding the opcode when an instruction starts on one page and ends
  on the next. Which pages are stepped is the CPU mode's choice
  ([CPU modes](#cpu-modes)): in exact mode (every recording and replay)
  every page with a start, in virtual mode those the debug registers do
  not cover. The launch's `cpu_mode` carries this, and children inherit
  it. A stepped image maps its marked pages without
  execute permission. Classification is a conservative filter: an
  unmarked executable page holds no candidate byte pattern at any offset,
  so it needs no decoding, and over-marking costs only time.
  What is mediated is decided by decoding the instruction a thread is
  about to run, wherever it starts, including hidden starts.
- **Entry and each instruction.** A fetch from a marked page faults
  (present, user, instruction fetch). From then on, before every resume,
  the kernel decodes up to 15 bytes at rip (across pages, counting marked
  pages as code). If none of them is on a marked page, the thread leaves
  stepping and runs natively. Mediated instructions go to the common
  policy (`ins_mediate`, `MECH_STEP`). `pushf`, `popf` and `iret` are
  emulated. Anything else runs alone: execute permission on its marked
  pages, TF set, one instruction, then the single-step trap takes the
  permission back. Ordinary instructions are stepped inside
  `worker_enter` without returning to the scheduler.
- **The common interface.** Every mechanism stops an instruction before it
  runs and calls `ins_mediate(sandbox, cr3, frame, mechanism)`. The
  policy, the profile and the recording do not depend on which mechanism
  did it: debug registers, CPUID faulting, stepping, or a future VMX or
  SVM exit, which would be one more `MECH_` name. `EIDOLON_LAUNCH_END`
  counts each (`mediated-guard=`, `mediated-fault=`, `mediated-step=`).
- **Processor-state transparency.** TF is ours only inside `gu_resume`.
  The saved flags always hold the program's own TF, so no call, report,
  recording entry or emulated `pushf` sees ours. `pushf`, `popf` and
  `iret` are the instructions that read or write TF.
  - `pushf` pushes the program's flags without RF.
  - `popf` keeps the CPU's ring-3 rules: IF and IOPL cannot change, RF is
    cleared.
  - `iret` is emulated for a 64-bit return to the program's own CS and SS
    at canonical addresses. Any other form runs natively, stepped, and
    invalidates the recording.

  If the stack cannot be read or written, the kernel first asks the
  demand pager. If that fails, the instruction runs natively, where it
  faults as it would anyway. If it completes instead, the recording is
  invalidated (`emulation-fallback`).
- **Cross-page instructions.** An instruction may start on an unmarked
  page and end on a marked one: the fetch of its tail faults, so stepping
  starts with rip on the unmarked page. An instruction on a marked page
  may end on the next page; execute permission is granted on every marked
  page its 15 bytes touch.
- **Executable aliases and mapping changes: restricted by construction.**
  Executable memory is the image's executable segments and nothing
  else, mapped once at load:
  - the loader refuses a segment that is both writable and executable;
  - every map call creates writable, non-executable pages;
  - the read-only call accepts only non-executable pages;
  - unmapping is confined to the anonymous range;
  - image frames are mapped once.

  So no executable byte can change and none can be reached through a
  writable alias. The gate checks both directions: writing code faults,
  and executing mapped data faults. Executable memory a program creates
  (a JIT) is future work under the rule in "Future executable memory"
  above.
- **Exception delivery.** Faults on a stepped instruction (a demand page
  fault, a counter read) are handled as without stepping, and the
  instruction is decoded again before it is retried. A fault the program
  ends on is reported with the program's flags. The native personality
  delivers no exceptions to the program, so there is no signal frame to
  clean.
- **Multicore: one thread at a time.** Execute permission is granted in
  page tables all of a sandbox's threads share. So a stepped sandbox never
  runs two threads at once: `worker_hardware_step` waits while any
  application processor holds a slice of it. Its threads still run, on
  any core, one after another.
  - Grant and take-back happen in kernel mode on the core that runs the
    thread. Every entry to and exit from ring 3 writes CR3, and PCID is
    off, so no core carries a translation across them.
  - Invariant, checked at every stop of a stepped sandbox: every marked
    page is non-executable (`gu_rt_step_sealed`). A breach invalidates
    the recording (`unsealed`) and is counted as `step-unsealed=N`.
- **What stepping cannot promise, never silently.** These invalidate the
  recording: the log gets a `'V'` mark, entries stop there, and the seal
  line says `guarantee=invalidated invalidated=REASON`. The run itself
  carries on unchanged.
  - `mov-ss-shadow`: a load of SS delays the single-step trap past the
    next instruction. A register load of the selector SS already holds is
    emulated instead: nothing a program can see changes, and no shadow is
    left. For any other load, the instruction after it is decoded too. If
    it is one stepping must not run, both run natively. QEMU 8.2's TCG
    traps inside the shadow anyway; QEMU 10's does not, which is how CI
    found that the register case needed emulating.
  - `program-trap-flag`: a program sets TF itself.
  - `iret-form`: an `iret` other than the one emulated.
  - `emulation-fallback`, and `unsealed`.
- **Mechanism independence.** A guarded image recorded with the debug
  registers and recorded stepped gives the same entries, call by call; the
  gate compares them. Only the header's informational mediation byte and
  its guarantee differ.
- **Cost.** A stepped page costs a trap per instruction run on it, so a
  hot loop on a marked page is slow. Measurements and where the cost
  comes from are in [the mediation study](cpu-mediation-study.md). Since
  the [CPU modes](#cpu-modes), an unrecorded launch is no longer left
  unmediated to avoid this cost: it runs in virtual mode, which uses the
  cheapest mechanism per page, or in native mode when asked.
- **Tested** (`check-guest-guard`, TCG, max, Haswell and Nehalem):
  - `cpuid` answered on a stepped page, after an emulated `iretq`, across
    two stepped pages, and entered from a clean page by a straddling
    instruction;
  - `pushf` gives the same flags stepped and native (`0x247`), and `popf`
    keeps the CPU's rules;
  - the RF and SS escapes both trapped when stepped, while the guard
    still lets RF through;
  - `rdrand` in an overflow image now ends as invalid;
  - overflow and stepping-fixture recordings are exact and replay;
  - the guard's and stepping's recordings match;
  - a register load of SS followed by `cpuid` is answered (emulated, no
    shadow), while a load of SS from memory followed by `cpuid` and a
    program's own TF invalidate (`mov-ss-shadow`, `program-trap-flag`),
    and their replays report `log-invalidated`;
  - code is not writable and data not executable;
  - `step-unsealed` never appears;
  - with four vCPUs, two threads that wait for each other run at once in
    a clean image and never in a stepped one, which still finishes;
  - `iret-form`: an `iretq` to ring 3 with a null SS (which the CPU
    refuses) invalidates the recording and its #GP ends the program;
  - `emulation-fallback`: a `pushfq` whose eight bytes straddle a stack
    page boundary runs natively and invalidates the recording;
  - `unsealed`, by fault injection: the `guest-native-smp-inject` kernel
    (`-DEIDOLON_STEP_INJECT_UNSEALED`, tests only) loses the revoke of
    the first stepped instruction that leaves the stepped pages. The
    recording is invalidated, `step-unsealed=1` is counted, and the page
    is sealed again (`gu_rt_step_reseal`), so both `cpuid`s that follow
    are still answered by stepping. Without the reseal the second ran
    natively; the gate was run against that build and failed.

  - a program's own `int1` on a stepped page ends it with its #DB, and is
    not taken for a step trap.

  **DR6.BS can be lost.** Under nested KVM on some Intel hosts (GitHub
  runners, Xeon 8573C, 24 December 2026), a single-step #DB now and then
  arrives with DR6.BS clear although the instruction completed. A #DB
  after a stepped instruction with no breakpoint hit and no `int1`
  stepped is taken as its trap; each is counted on `EIDOLON_LAUNCH_END`
  as `step-dr6-lost=N`, and an unclaimed #DB prints `EIDOLON_STEP_TRAP`.

  Every invalidated recording's replay reports `log-invalidated`.
  Not tested: stepping on a machine where cpuid faults (KVM, not yet run).

### The debug-register guard and exactness

Reviewed for R4.4. The guard alone cannot claim exactness. A ring-3
`iretq` that sets RF suppresses the breakpoint on the next instruction
(measured on TCG: that `cpuid` runs natively). The architecture also
allows a breakpoint after a load of SS to be lost (TCG traps it).
Neither can be closed without decoding every instruction. So a recording
made with the debug registers would be `conditional`. Since the
[CPU modes](#cpu-modes), every recording runs in exact mode, which never
uses the debug registers: recordings are exact or invalidated, never
conditional. Replays run exact too, so a replay never depends on the
guard. The debug registers remain a mechanism of the virtual mode,
where an unrecorded program that suppresses its own breakpoint sees the
CPU's answer: a program can opt out of the contract that way, and the
mode says so. A clean image is exact
with or without the guard. That rests on two facts: the scan reads every
executable byte at load, and no executable byte can change afterwards
(above).

### CPU modes

R4.4, 23 December 2026. Recording observes a run; it must not change the
machine the program sees. So the CPU a program sees is set by the
launch's CPU mode, never by whether it is recorded or by how many starts
its image has:

```
run [--cpu virtual|exact|native] PATH ...
```

| Mode | What the program sees | Mechanisms | Recorded |
| --- | --- | --- | --- |
| `virtual` (the default) | The virtual profile and the inventory's answers, unless the program suppresses its own breakpoint (RF, or after a load of SS) on a page the debug registers cover | Per class and page, the cheapest that holds: CPUID faulting for `cpuid` where on; the debug registers for whole pages, fewest starts first, while four slots last; stepping for the rest | Runs exact instead |
| `exact` | The virtual profile and the inventory's answers, with no way out short of invalidation | CPUID faulting where on, stepping for every other start | Yes |
| `native` | The CPU's own answers: `cpuid` is not mediated, CPUID faulting is turned off for its slices, `rdrand` and the rest run as the CPU runs them | None | Refused: `record-needs-virtual-cpu`, or `EIDOLON_RECORDING_REFUSED reason=cpu-native` for a recording the settings asked for |

- **One contract.** `virtual` and `exact` present the same profile; the
  gate runs one program in the default, virtual, exact and recorded
  launches and requires identical output. A program sees the native CPU
  only when its launch says `--cpu native`, and `EIDOLON_LAUNCH_BEGIN`
  reports the mode (`cpu=`) every time.
- **Guarantees asked for are honoured or refused.** A recording always
  runs exact. A recording that asks for the native CPU is refused, not
  downgraded. Exact mode has no size threshold: an image with many starts
  is slower, not less mediated.
- **Children** inherit their parent's mode.
- **Replays** run exact (`replay_mediation`).

### Scan classes from boot probes

R4.4. The scan marks only the instruction classes this machine actually
executes. CPUID's feature bits cannot decide that: QEMU's TCG runs
`rdpid` whatever CPUID says, and runs `xbegin`'s encoding (C7 F8) as
`mov $imm32,%eax` because it has no XBEGIN decoder. So at boot, after the
kernel's IDT is installed, the kernel executes each candidate once in
ring 0 (`machine_probe_classes`, `guest/kernel_platform.inc`) and
recovers from the fault it may raise (`gu_probe_rip`, `.Lkernel_fault`
in `guest/guest_enter.S`):

- `rdrand`, `rdseed`, `rdpid`: kept when the instruction does not #UD
  (`rdpid` shares `rdseed`'s class bit);
- `xgetbv` with index 1: kept when it runs (index 0 needs no mediation
  of its own: it returns the contract's XCR0);
- `xbegin`: kept when it runs and does not leave EAX as a `mov` would;
- `cpuid`: kept unless CPUID faulting is on.

`EIDOLON_MACHINE_SCAN scan=...` reports the result (TCG: Haswell
`cpuid,rdrand,rdseed`, max `cpuid,xgetbv,rdrand,rdseed`, Nehalem
`cpuid`). An unkept class is left to the CPU, which faults on it (the
program ends `invalid-instruction`, as when mediated) or, for TCG's
`xbegin`, runs a deterministic `mov`. `tools/guard_scan.py --classes`
reproduces the kernel's scan for the gate.

### The virtual profile as a contract

The profile is what `cpuid` answers a stored launch, with the
architectural state it promises: the ring-3 CR4 bits and XCR0. It is an
object of its own (`guest/kernel_vcpu_profile.inc`):

- **Versions.** Profile format 1 and instruction policy 1. A change to the
  encoding bumps the format; a change to what any instruction is given
  (the masks below, or a row of the inventory) bumps the policy.
- **Encoding and id.** A canonical little-endian encoding: `VCPU`,
  format, policy, kind, XCR0, CR4, the number of leaves, then each leaf
  and subleaf with its four registers, in ascending order. The id is the
  SHA-256 of that encoding with the kind byte zeroed, so a recorded
  profile keeps the id of the profile it was recorded from. Each boot
  reports `EIDOLON_VCPU_PROFILE kind=native-derived format=01 policy=01
  leaves=NN id=...` (the first 16 bytes of the id).
- **Kinds.** *Native-derived*, the default: built once per boot on the
  boot processor from that CPU's answers through the masks below, so a
  program sees the features it can use, and nothing that differs by
  core. *Recorded*: decoded from a recording, and what its replay answers
  from. *Portable*, a defined baseline for running across machines, is
  reserved and not built.
- **Consistency with what Eidolon preserves.** XSAVE and OSXSAVE appear
  only when the machine contract enables OSXSAVE. The AVX family (AVX,
  FMA, F16C, AVX2) appears only when XCR0 enables both SSE and AVX state.
  Leaf 0xD subleaf 0 reports exactly the contract's XCR0 (EAX, EDX) and
  the save-area size for it (EBX and ECX), and `xgetbv(0)` returns that
  XCR0. Every context switch saves and restores the same components
  (`guest_enter.S`, XSAVE with that XCR0), so what a program is told it
  has is what it keeps. A machine whose XSAVE area exceeds the kernel's
  buffer gets FXSAVE only, and its profile then reports neither XSAVE nor
  AVX.
- **The masks** (policy 1):
  - Leaf 0: the highest leaf served (1, 7 or 0xD) and the CPU's vendor.
  - Leaf 1: the signature; EBX keeps only the CLFLUSH line size and
    reports one logical processor, APIC ID 0; ECX keeps SSE3, PCLMULQDQ,
    SSSE3, FMA, CMPXCHG16B, SSE4.1, SSE4.2, MOVBE, POPCNT, AES, XSAVE,
    OSXSAVE, AVX and F16C (subject to the consistency rule); EDX keeps
    FPU, TSC, CX8, CMOV, CLFSH, MMX, FXSR, SSE and SSE2.
  - Leaf 7, subleaf 0: EBX keeps BMI1, AVX2, BMI2, ERMS, ADX and SHA.
  - Leaf 0xD: subleaf 0 as above; subleaf 2 (the AVX component) when
    AVX state is enabled; subleaf 1 reads as zeros, offering none of
    XSAVEOPT, XSAVEC, XGETBV1 or XSAVES.
  - 0x80000000: 0x80000001 at most. 0x80000001: ECX keeps LAHF and LZCNT,
    EDX keeps NX and long mode.
  - Every other leaf and subleaf, including 0xB, the hypervisor leaves
    and every bit not listed (rdrand, rdseed, rdpid, TSX, monitor/wait,
    performance counters, rdtscp, the hypervisor bit), reads as zeros.
- **Replay.** A recording carries its profile whole, with its id. A replay
  answers from the recorded profile, once this machine is shown to
  satisfy it: the same format, policy, CR4 bits and XCR0; every feature
  bit the recording offered (leaf 1 ECX and EDX, leaf 7 EBX, 0x80000001
  ECX and EDX) is offered here; and every other value is the same.
  Otherwise the replay is refused with `cpu-profile-unsatisfiable`. Vendor,
  signature, hypervisor and the machine contract are still compared
  separately, so a model alone never decides.

Not advertising an instruction does not prevent it: every instruction the
profile leaves out is also in the inventory below, with what stops it.

### Recording eligibility

A recording says what it guarantees, in its header and on
`EIDOLON_RECORDING_BEGIN`, `EIDOLON_RECORDING` and `EIDOLON_REPLAY_BEGIN`
(`guarantee=exact|conditional profile=ID`). A reader does not infer it
from messages printed during the run.

| Image | Runs | Recorded | Guarantee |
| --- | --- | --- | --- |
| Clean: no instruction from the inventory's mediated rows | Yes | Yes | Exact, under the plan's other rules |
| Any image with starts | Yes, in every mode | Yes, in exact mode: CPUID faulting where on, stepping for every other start | Exact, under the plan's other rules (R4.4) |
| Any image, `--cpu native` | Yes, with the CPU's own answers | Refused (`record-needs-virtual-cpu`) | None |
| `cpuid` only, where it faults (R4.3) | Yes | Yes | Exact, under the plan's other rules |
| Any, after the run did something its mediation cannot promise ([page stepping](#page-stepping-as-built)) | Yes, unchanged | Up to that point: the log is marked (`'V'`) and its entries stop | `guarantee=invalidated invalidated=REASON`; a replay reproduces the run to the mark and reports `log-invalidated` |

The header (format 2) also names the mediation (bits: 1 the debug
registers, 2 CPUID faulting, 4 page stepping) and the number of starts.
The mediation byte is informational: a replay chooses its own (CPUID
faulting where on, stepping for every other start), and nothing in an
entry depends on which mechanism answered, so a recording made under one
replays under another ([mechanism independence](#page-stepping-as-built)).
No image is refused a recording any more.

### The instruction inventory

The authoritative list of what a stored program can observe about the
machine outside its calls, and what each is given. A row changes only
with the policy version.

| Category | Instructions | Policy | Mechanism | Status |
| --- | --- | --- | --- | --- |
| Processor identity | `cpuid` | Virtual profile | CPUID faulting where offered (R4.3); otherwise debug registers (virtual mode, R4.1) or page stepping (R4.4) | Mediated in every stored image, except in native mode |
| Processor state | `xgetbv` | XCR0 from the profile for index 0; any other index ends the program (the profile offers no XGETBV1) | Debug registers or page stepping | Mediated in every stored image (R4.2, R4.4) |
| | `xsave`, `xrstor`, `fxsave`, `fxrstor` | The component set XCR0 enables | None needed | Deterministic for the program's own state |
| | `xsaveopt`, `xsavec`, `xsaves`, `xgetbv(1)` | Absent from the profile: their results depend on hardware tracking of state in use | `xgetbv(1)`: invalid, by either mechanism; the others none yet: not scan candidates | Open for `xsaveopt` and `xsavec`, which run where the CPU has them; R4.5 (`xsaves` faults in ring 3) |
| Time | `rdtsc`, `rdtscp` | Monotonic nanoseconds with the `clock` grant, a count of readings without; logged in a recording | CR4.TSD (#GP), `counter_instruction` | Mediated (L7) |
| | `rdpru` | Invalid | CR4.TSD | Faults (L7) |
| Entropy | `rdrand`, `rdseed` | Invalid; randomness comes from `GU_RANDOM` | Debug registers or page stepping | Mediated in every stored image |
| CPU identity | `rdpid` | Invalid | Debug registers or page stepping | Mediated in every stored image |
| | `rdtscp`'s TSC_AUX | Zero | CR4.TSD | Mediated (L7) |
| | `sgdt`, `sidt`, `sldt`, `str`, `smsw` | Fault | CR4.UMIP | Only where the CPU has UMIP (F3); otherwise they run and can reveal the core: open |
| Performance counters | `rdpmc` | Fault | CR4.PCE clear | Faults on every core (R0) |
| Transactional execution | `xbegin` | Invalid | Debug registers or page stepping | Mediated in every stored image; `xend`, `xabort` and `xtest` without a transaction behave as on a CPU without TSX only where the CPU lacks TSX |
| Segment bases | `rdfsbase` and family | Fault | CR4.FSGSBASE clear | Faults (L7) |
| Waiting | `umonitor`, `umwait`, `tpause` | Absent from the profile | None yet: not scan candidates | Open: not mediated; R4.5 |
| Protection keys | `rdpkru`, `wrpkru` | Fault | CR4.PKE clear | Faults |
| Fast system calls | `syscall`, `sysenter` | Fault | EFER.SCE clear, SYSENTER_CS zero | Faults |
| Trap flag | `pushf`, `popf`, `iret` on a stepped page | As the CPU: the program's own TF, never stepping's | Emulated by page stepping | Mediated (R4.4); a program that sets TF itself invalidates its recording |

### Native validation

TCG results are evidence about TCG. Before any guarantee is claimed for
KVM or hardware, each mechanism must be run there and its results
recorded: breakpoint delivery at every start, suppression after RF and
after a load of SS, the profile on every core, CPUID faulting where the
CPU offers it, and an exact replay of each fixture. Until then the
recordings' guarantees hold for the TCG models the gate runs, and the
plan says so wherever it states one.

KVM validation and bare-metal validation are different evidence and are
kept apart ([hardware testing](hardware-testing.md)). The run for R4.3 is
KVM validation, on any Linux host with KVM, AMD included:

```
make validate-kvm
```

It is strict: for each CPU model it boots the guard-only kernel and then
the default one, requires the same profile id and answers, and fails
unless the default kernel turned CPUID faulting on and the fault, not the
guard, answered `cpuid`. A pass shows the kernel's side; KVM emulates the
fault itself, so a CPU's side needs a bare-metal boot. Off TCG the escape
results are reported, not pinned.

## Durable recordings (R5)

- **Identity.** A recording belongs to an execution. It is linked by the
  durable execution ID the [discovery design](discovery-design.md) gives
  each launch (§4.5), with the launch receipt naming the log's digest.
- **Access.** A recording is an observation of the launching principal and
  follows the same rule as other observation records (§4.3): it lives in
  that principal's domain and is visible to them and whoever they grant.
  Revision 1's rule (every grant the launch held) is dropped in favour of
  the one rule the system already has.
- **Secrets.** A log holds every byte the program read, including typed
  input and entropy. A program that made a key from `GU_RANDOM` has that
  key's material in its log. Hence recording is off by default
  (decision 4), a `no-record` mark on a launch overrides any inherited
  setting, and the header says whether the launch held the `input` or
  `random` grant, so retention can treat those logs separately
  (decision 5).
- **File reads.** Each read entry carries the object identity, generation,
  offset, length and digest. Bytes are stored (once) until EidolonFS has
  dependent retention; after that a sealed log may hold the generation and
  drop the bytes.

## Child trees (R6)

Sandboxes share no memory, so each has its own log, and a parent's log
names its children's digests. The tree-wide order stamp lets a tree replay
put console output back in its original order. Each member also replays
alone, with its children served from its own log.

## Threads

Threads share memory, so the order they run in is an input.

**R7: one at a time.** While recording, a sandbox has one running thread
at a time, on any core of its pool, and switches only at native calls.
This is a scheduling limit on the sandbox, not a pin to a core, so pools,
lending and resizing work as usual. It needs a wait-and-wake call, which
the thread contract lacks anyway: today a thread can only spin or poll. A
thread that exhausts its slice without a call is marked in the log, and
replay reports that the run needs R8 or R10.

**R8: yield points, for code Eidolon compiles.** Lub already plans one
poll at loop back-edges and function entry, for collection, cancellation,
budgets and debugger breaks. [Lub decision
0003](https://github.com/Earnest-Williams/lub/blob/main/docs/decisions/0003-polls-count-down.md)
makes that poll a countdown, in every build (decision 7). At zero the
thread calls `GU_YIELD`, and the kernel returns any pending request and
the next allowance. That result is an ordinary log entry, so preemption
replays exactly on any machine, TCG included, with no performance
counters. Nothing outside a thread writes a flag for its polls to read;
that would itself be an unrecorded input. Lub's isolates need less still: where messages are
all they share, only the order of messages is recorded. Both are Lub
roadmap items.

**R10: performance counters, for foreign threaded code.** As revision 1's
R9: preemption points recorded as a count of retired conditional branches
plus the instruction address, the method `rr` uses. Hardware and KVM only;
TCG reports it unsupported. It is last because nothing in Eidolon's own
toolchain needs it.

## Exact outside ends (R9)

For a single thread, without counters. The end record holds the registers
and a digest of writable memory at the moment of the end. Replay runs to
the last call, sets a breakpoint at the recorded instruction address, and
at each hit compares registers, then the memory digest. The first full
match is the stop. If the same state occurs earlier, the program was in a
cycle and the two points cannot be told apart by any later behaviour.
Replay's own budget bounds the search; if it runs out, replay says so.
The digest costs one pass over writable backing and fixed writable
state, paid only by a recorded run that ends from outside. Untouched
anonymous reservations have a canonical zero state and do not need to
be materialized to hash them. The search uses one debug register, so
until the guard's second version R9 covers images whose guard needs at
most three.

## Milestones

Hours are estimates for one experienced engineer, including tests.

**R0. Machine contract and audit (M, 60–120 h).** *Done when:*
- the contract is identical on every core at 1, 2 and 4 virtual CPUs;
- `rdtsc` readings come from the kernel; without the `clock` grant they
  are the same on every run; `rdpmc` faults; `sgdt` faults where UMIP
  exists;
- a two-sandbox fixture cannot pass a value through any segment register,
  and a selector a thread loads survives an interrupt;
- the Luau seed fallback and a personality program reading `rdtsc` work;
- the invariant checker passes a fixture using every call and every
  deferred completion;
- R0 reports whether the pinned QEMU offers CPUID faulting.

*Done 20 December 2026.* `check-guest-machine-contract` (workflow
`l7-machine.yml`) boots `max` at 1, 2 and 4 virtual CPUs and Haswell and
Nehalem at 1. It requires each application processor's reported CR4 and
XCR0 to equal the boot core's, and runs the counter, `sgdt` and a new
`rdpmc` probe on every core; `rdpmc` faults everywhere. Counter readings
without the clock grant are 1, 2, 3, 4 on every run and every core. The
segment fixtures are L7's. The Linux personality's startup cookie and
Luau's `math.random` seed fallback both read `rdtsc` and work under
emulation: `check-guest-ring3` and the no-entropy profile of
`check-guest-native-time`, both now run by `r0-replay-invariants.yml`.
The invariant checker and the CPUID-faulting report are described above.

**R1. Recording, one thread (M, 80–150 h).** *Done when* a fixture using
every call produces a log matching an independently written expectation; a
clock call answered on an application processor appears in order; an
unassigned call number is recorded with no code change; the log is charged
to the right account; a log at its limit is marked partial while the run
carries on.

*Done 20 December 2026* (`check-guest-record`):
- a recorded run of the replay-calls fixture shows the program what an
  unrecorded run does, and its log holds the 30 calls apart from output
  in the order the test expects from reading the fixture (with the four
  later completions), the program's output, and mailboxes that all
  rebuild from the log;
- counter reads are entries with the emulated values;
- an unassigned call number is the end's open call, with no code for it;
- 40 calls answered on an application processor appear in order;
- every kept log's frames are owned by the recording account, and each
  launch receipt names its recording;
- a 64 KiB log is marked partial after 331 entries and the run's output
  is unchanged.

**R2. Replay, one thread (M, 100–200 h).** *Done when:*
- every R1 fixture replays with identical output, staged edit and end;
- a faulting fixture replays to the same fault, address and registers;
- a rebuilt image with one changed call diverges at that call, by name;
- a map the original was refused is refused in replay with frames free,
  and a replay short of frames reports its environment, not a divergence;
- a run longer than one request window replays to its end;
- replay changes nothing on disk, prompts nobody and publishes nothing,
  and works after the files the program read are changed or deleted;
- comparison mode accepts an image rebuilt with a different layout.

*Done 20 December 2026* (`check-guest-replay`):
- replay-calls (81 entries), a counter reader, an unassigned call, a
  faulting `rdpmc`, a page fault at a recorded address and 40 calls
  answered on an application processor each replay to the recorded end,
  registers, vector state and address included, prompting nobody and
  leaving the volume's generation unchanged;
- a launch that read a file and staged a write replays after the edit was
  published and the file changed, and the replay stages nothing;
- an image with one changed call diverges at entry 42 (expected `clock`,
  got `random`); the same program laid out at other addresses matches in
  comparison mode;
- a map refused over budget is refused in a replay that has memory for
  it; a replay with less memory than a recorded map reports its
  environment, not a divergence; a partial log reports the log;
- a resident run of 18,034 calls, more than one request window, replays
  to its end.
Not tested: a file deleted after recording (no console command deletes
one; replay opens no granted file either way).

**R3. The gate (S, 30–60 h).** *Done when* every stored-program gate case
records and replays on 1, 2 and 4 virtual CPUs, and the deliberate-leak
fixture fails the gate. *Done 21 December 2026*
([as built](#the-gate-as-built)), with these exceptions named in the
gate's report: thread and child-tree cases (R6, R7), the `cpuid` leak on
application processors (R4), and the pinned-kernel corpora (J4, J6).

**R4. Virtual profile and guard (M–L, 100–200 h),** in five steps, in
this order (Earnest's review, 23 December 2026):
- **R4.1, initial guard and profile.** *Done 23 December.* Fixtures using
  `cpuid`, `rdrand`, `rdseed`, `rdpid` and `xbegin` are classified,
  trapped and answered as specified; an instruction hidden inside
  another's bytes is trapped when jumped to and not when the enclosing
  instruction runs; existing gate programs behave the same with the guard
  on (`which-cpu` aside, by design); an image over capacity is `overflow`.
- **R4.2, profile and recording contract.** *Done 23 December.* The profile
  is versioned, encoded and identified, consistent with XCR0 and XSAVE,
  carried whole in each recording and served in its replay; recordings
  state their guarantee and overflow images are not recorded; policy is
  separate from mechanism; the inventory above is the one list.
- **R4.3, CPUID faulting.** Detect it, serve the same profile through it
  with no debug register spent on `cpuid`, and keep the debug registers
  where it is absent (TCG has none, so the gate must also exercise the
  fallback). *Done when* the same fixtures pass both ways on a machine
  that offers it. Built 23 December ([as built](#cpuid-faulting-as-built)):
  the "done when" was met under KVM on 24 December 2026 (GitHub runner,
  AMD EPYC 7763). Bare metal not run.
- **R4.4, general mediation.** Remove the four-start limit without
  weakening any guarantee. The mechanism is to be reviewed before it is
  built, especially if it rewrites executable code. *Done when* the
  overflow fixture is recorded with an exact guarantee and replays.
  Earnest chose page stepping (23 December), without code rewriting.
  Built the same day ([as built](#page-stepping-as-built)): the overflow
  fixtures are recorded exactly and replay, under TCG; the faulting
  machine's side of the gate has not run (see R4.3).
- **R4.5, compatibility and validation.** The C++ `std::random_device`
  fixture records and replays; executable mappings follow the rule below;
  multicore migration; [native validation](#native-validation) on KVM and
  hardware.

**R5. Durable recordings (S–M, 40–100 h).** Needs durable launch receipts
and execution identities. *Done when* a log recorded before a cold reboot
replays after it, a principal outside the owner's grants cannot read it,
and a `no-record` launch leaves none.

**R6. Child trees (M, 60–120 h).** *Done when* a parent with two children
replays as a tree with console output in the original order, and each
member replays alone.

**R7. Threads, one at a time (M, 100–200 h).** *Done when* a fixture with
several threads and locks built on wait-and-wake replays exactly across
1,000 seeded recordings while its pool is resized, and a spinning fixture
is marked.

**R8. Yield points and isolates (M on Eidolon's side, 60–120 h; the
compiler work is Lub's).** *Done when* a Lub fixture with a spinning
thread records and replays exactly under TCG.

**R9. Exact outside ends (S–M, 40–100 h).** *Done when* single-threaded
runs ended by timeout, the console, and first-touch out-of-memory replay
to the recorded instruction. The OOM fixture must replay with more
available memory than in the original. A run whose search exceeds the
replay budget says so.

**R10. Performance-counter preemption (L, 200–400 h).** *Done when* a
foreign spinning fixture replays exactly on hardware or KVM, and TCG
reports it unsupported.

**Totals:** about **270–530 hours** to exact single-threaded replay
enforced by the gate (R0–R3); **410–830** with the guard and durable
recordings (R0–R5); **870–1,770** for everything.

**Order:** R0 → R1 → R2 → R3, then R4. R5 waits for durable receipts. R6
needs R2. R7 needs R2 and the wait-and-wake call. R8 needs R7 and Lub. R9
needs R2. R10 needs R7.

| Revision 1 | Revision 2 |
| --- | --- |
| R0 audit, R1 cycle counter | R0, widened to the whole contract |
| R2 admission scan, R7 CPUID | R4 |
| R3 recording, R4 replay | R1, R2 |
| (none) | R3 the gate |
| R5 durable logs, R6 child trees | R5, R6 |
| R8 cooperative threads | R7 |
| (none) | R8 yield points and isolates |
| R10 exact outside ends (needed R9) | R9 (needs only R2) |
| R9 precise preemption | R10 |

## Uses once it exists

- **Trials.** The convergence plan's trial steps (J4, J5) record every
  candidate. A failed trial ships with a log that reproduces it.
- **Oracles.** Within one kernel revision, recorded runs are fixtures.
  Across revisions and compilers, comparison mode applies, and recordings
  are regenerated (rule 7).
- **Provenance.** With R5, every staged edit links to the program bytes,
  inputs and grants that produced it. Reads are native calls, so this
  holds for guarded and overflow images too.
- **The discovery tool.** "Which run wrote this, and what did it read?"
  is a query over receipts and logs, under the caller's own authority.

## Risks

- **A leak this plan also missed.** R3 exists for this. The remaining
  exposure is a leak no gate program exercises.
- **The guard behaves differently on TCG, KVM and hardware.** R4 tests
  breakpoints before building on them. If they prove unreliable, the
  fallback is revision 1's: classify, pin and accept divergence.
- **Trapping `rdtsc` slows programs that read it often,** and with the
  `clock` grant each reading is a log entry. A loop on `rdtsc` fills its
  log; it then goes partial, as designed.
- **Always-on yield points cost Lub code a little** on every loop: a
  decrement and a rarely taken branch where a flag test was planned. Lub
  measures it when its first back end emits polls.
- **Secrets in logs.** See R5 and decisions 4 and 5.

## Decisions taken

Earnest accepted 1, 2 and 4 on 7 December 2026 and asked that the other
five be settled to follow from them. They were, the same day, by the
plan's author (Claude); each says which accepted decision it rests on.

1. **One machine, recorded or not** (Earnest). Every stored launch gets
   trapped `rdtsc`, virtual `cpuid` and per-thread selectors, whether or
   not it is recorded. This also closes `rdtsc` as an ungranted clock.
2. **`rdtsc` without the `clock` grant returns a count of readings,** not
   time (Earnest). With the grant it returns monotonic nanoseconds.
3. **`rdrand`, `rdseed`, `rdpid` and `xbegin` end the program as invalid
   instructions.** From 1: the one machine has one virtual CPU, and that
   CPU lacks them. Emulating them would make the profile claim one thing
   and the machine do another. Randomness comes from `GU_RANDOM`.
4. **Recording is a switch that defaults to off** (Earnest), set
   system-wide, per sandbox profile and per launch, each level inheriting
   from the one above, and lockable, like the other switches in
   [settings that inherit](future-systems-plan.md#4-settings-that-inherit-m).
   Trial profiles turn it on.
5. **A launch holding the `input` or `random` grant is recorded like any
   other** when the switch is on. From 4: the switch is already off unless
   someone turned it on, and a log is visible only to the launching
   principal, who typed that input and was entitled to that entropy. A
   second rule would leave some failed runs with no recording, and those
   are the runs recording is for. Two safeguards instead: `no-record` on a
   launch always wins, and the header marks which of the two grants the
   launch held.
6. **The guard's limit is accepted.** From 1: an always-on machine cannot
   refuse ordinary programs, so candidates are trapped, not refused, and a
   program that defeats its own guard only spoils its own recording.
   `clean` remains the strict class, and a caller may require it.
7. **Lub output always has yield points,** not only in a recording build.
   From 1: a recording build would be a different program from the one
   that failed. Recorded in Lub as decision 0003.
8. **File reads are stored as bytes, once,** with identity, generation
   and digest on every entry; a sealed log may hold the generation and
   drop the bytes once EidolonFS has dependent retention. From 4: a
   recording someone asked for must replay after the files change, which
   is the point of asking.
