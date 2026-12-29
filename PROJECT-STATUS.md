# EidolonOS: M107 stored programs

**What it is for:** [the purpose page](docs/purpose.md), confirmed
7 December 2026. Eidolon is first a proof of concept.

## Now

*Updated 29 December 2026.*

- **Priority (Earnest, 23 December):** a system he can boot, write Lub
  programs in and use for persistent work. Its image is `guest-workbench`,
  driven by `tools/workbench.py`; see [workbench](docs/workbench.md).
- **Just finished:** U5, four file inputs, a directory listing and streamed
  foreground output with an operator limit. U1 through U8 are done.
- **W4 editor:** the native shell now has `:edit PATH`, a line editor in
  Luau with separate document, command and storage layers.
- **Open in that plan:** optional W4 (directory export and live export).
  After that, what Earnest finds by using it, and
  the first live connection between two programs (next item).
- **Also in progress:** [deterministic replay](docs/native-replay.md).
  R0 to R4.4 are built, with the validation limits stated there. R4.5 and
  everything from R5 on are not.
- **After the workbench plan (Earnest, 26 December):** live connections
  between programs, starting with the contract and one connection
  ([milestones 1 and 2](docs/future-systems-plan.md#15-live-connections-panes-and-desktops-l)).
  Panes, desktops and the later steps are not scheduled. The design is the
  [live connections plan](docs/live-connections-plan.md).

**Reference:** 7 December 2026, x86-64 UEFI, QEMU Q35 under TCG. The default
native image uses one vCPU. The opt-in SMP runtime is tested at 1, 2 and 4
vCPUs, and the isolated AP bootstrap is tested up to 16 vCPUs.
Eidolon is an experimental operating-system seed. It boots its own kernel,
selects supported bindings from discovered hardware, runs a native Luau shell
in ring 3, and persists explicitly approved changes on EidolonFS over NVMe.
This is not yet a general-purpose OS or a real-hardware compatibility claim.

[Development history](docs/history/README.md) ·
[Launch limits](docs/native-launch-contract.md#the-contract) ·
[Runtime limits](docs/current-runtime.md#processes-threads-and-core-pools) ·
[Storage and package limits](docs/current-storage.md#eidolonfs-and-its-limits)

**No version is stable yet.** Milestones are development checkpoints, not
released builds. There are no milestone builds anyone depends on. Until
Earnest explicitly declares a stable point, nothing in any version
constrains a later version. That includes:

- on-disk formats;
- receipt and log ledgers;
- wire and status codes;
- console commands, and Luau and C APIs.

A later version may change or drop any of them without compatibility code,
migration or a feature bit. See
[no compatibility commitments yet](docs/current-verification.md#no-compatibility-commitments-yet).

**M107:** [A stored program runs under an explicit start-up contract](docs/native-launch-contract.md).
The default native console's `run` command starts a committed static ELF from
`/work` in a fresh leased worker. The program gets bounded arguments, a time
budget that also bounds input waits, a live-memory budget, and capability
handles instead of paths; console output is the only default grant. Every
refusal is named, every end leaves a boot-local receipt, and all frames
return. `mkefs` now formats new volumes with stable 128-bit identities.

**Processes, threads and core pools:** The opt-in
[`guest-native-smp-probe` image](docs/native-processes-and-core-pools.md)
runs bounded native sandbox trees and threads on additional processors.
`run` and `start` return to the controller; to send input to a program
with an input grant, address its job explicitly. The boot processor
keeps control of kernel services and sleeps between scheduler wakes
rather than polling at full load.
An AP that does not return a slice within 250 ms is taken out of service for
this boot and its sandbox is ended without halting the console. Backing that
the AP may still access is retained until reboot. Quotas use per-AP timer
calibration validated on Q35; this is not a physical-hardware SMP claim.

**M106:** [Static ELF from storage: validation first](docs/native-static-elf-inspection.md)
checks the layout of one committed file through a read lease, without
mapping or running it.

Also since M105: [PCIe extended configuration (ECAM)](docs/x64-pcie-ecam.md) on
Q35, a polled [USB boot keyboard](docs/x64-usb-boot-keyboard.md) on QEMU's
xHCI, [named sandbox settings](docs/native-sandbox-settings.md), fixed native
worker backing leased per incarnation
([frame ownership](docs/native-worker-frame-ownership.md)), and
[defensive bounds](docs/defensive-bounds.md) from code review.

**M105:** [Boot-local copy-on-write working copies](docs/history/native-workspaces-m105.md)
give a directory-granted Luau worker a retained pre-action view and private
read-your-writes edits. Only the controller can publish them to the live view.

**M104:** [Directory capabilities and multi-file drafts](docs/history/native-directory-drafts-m104.md)
give native Luau one explicit writable directory. The controller publishes
the ordered edits and receipt together; the Q35 gate checks both sides of
publication across broker loss.

**Since M107 (5 to 7 December 2026):**

- stored programs can hold a read-only directory grant and a write grant
  that proposes one edit for the controller to commit or discard
  ([launch contract](docs/native-launch-contract.md));
- `ls` and `find` on the native console
  ([current storage](docs/current-storage.md));
- steps J0 to J6 of the [Lub convergence plan](docs/lub-convergence.md)
  merged: stored ELF admission as a host gate, a batch runner for stored
  programs, the Lub S3 corpus and M1 fixture run on Q35, and a build
  handoff that validates a sealed C build before promoting a binding;
- plans, not implemented: the [discovery design](docs/discovery-design.md)
  (approved baseline), the [Eidolon protocol](docs/eidolon-protocol.md) and
  the [live connections plan](docs/live-connections-plan.md);
- a [review of the plans and documents](docs/review-2026-12-07.md);
- [memory](docs/native-memory-plan.md) stages M1 and M2: a stored program
  may use up to 504 MiB, the frame pool takes every eligible frame on
  machines of any tested size (256 MiB to 6 GiB), and anonymous memory is
  backed at first touch;
- the [host model link](docs/host-model-capability.md) over COM2: framed,
  checked requests with message lists and 64 KiB replies, a configurable
  wait, and a Luau `model.complete` call;
- resident launches (`start --resident`, per-period CPU, call and output
  budgets; [launch contract](docs/native-launch-contract.md)),
  [durable conversations](docs/conversation.md), and the Lub compiler
  run under the sealed [build handoff](docs/lub-convergence.md);
- `guest/guest_kernel.c` split by subject into `guest/kernel_*.inc`.

## Read this first

- [What Eidolon is for](docs/purpose.md)
- [Architecture and failure boundaries](docs/current-architecture.md)
- [Storage, NVMe, packages, and recovery](docs/current-storage.md), and the [storage contract](docs/storage-contract.md)
- [Native Luau, memory, and broker](docs/current-runtime.md)
- [Hardware discovery, adaptation, and ports](docs/current-hardware.md)
- [Building, testing, and reading the evidence](docs/current-verification.md)
- [Decisions and next steps, in dependency order](docs/current-roadmap.md)
- [Historical milestone overview through M89](docs/history/milestone-history-through-m89.md)

**Labels used here:** *Default* means active in the named reference image,
not necessarily built by bare `make`. *Opt-in* means a separate selectable
image or build option. *Experiment* means it does not establish a production
contract. *Planned* means not delivered. Evidence is specific to the
machine, image, and failure cases named.

| System | What is available now | Main gap |
| --- | --- | --- |
| UEFI seed and boot | Default bring-up image exits firmware, transfers a bounded handoff, inventories the machine, and emits a composition plan. Separate selector images exercise boot trials and paired rollback. | No unified installer or general signed update/recovery system. |
| Hardware and code adaptation | x64 CPU/PCI discovery, read-only/reference peripheral probes, safe candidate recipes, and separate architecture experiments. | No arbitrary driver synthesis, generic hotplug, or physical certification. |
| Memory | Q35 frame ownership, limits/reservations/delegation, 16 recovery frames, default on-demand native arenas, leased Luau executable and user stack pages, DMA quarantine, and leased broker task memory. In the SMP image, reusing a sandbox's backing requires acknowledgment from every AP that was still using its mappings. | Not all fixed objects or legacy profiles use the pool. No general SMP memory-management or IOMMU claim. |
| Processes and cores | Bounded stored-program children and threads, plus opt-in Q35 AP execution, background jobs and dedicated/shared core pools. The multiprocessor controller can keep opted-in resident jobs across reboot. | Boot-core kernel services and fixed prototype limits. Calibrated quotas have no physical-hardware verification. |
| Native shell | Ring-3 Luau source compiler, interpreter, REPL, stored source and package loading; the `os` library over kernel clocks (M98). | No JIT, general process ABI, POSIX shell or pipeline system. |
| Storage | Resident 4 KiB CoW EidolonFS, scoped drafts, explicit controller publication, pins, streamed unpublished objects, and native NVMe recovery. | A bounded prototype, not a general-purpose VFS, native content-chunked filesystem, or GPU mapping stack. |
| Broker | Standalone counter/scoped/multi-client variants; M90 opt-in journal; M91 opt-in ordinary `fs` dispatch with controller receipts; M92 brokers Luau package lookup and source reads; M93 rotates ordinary commit receipts without admitting old IDs; M94 makes this the default native path. | Direct storage remains an explicit diagnostic fallback. Controller package commands are fenced but keep their own publication protocol. |
| Software and content | Versioned packages, explicit access, exact module dependencies, whole-payload sharing, bounded decoders, and transactional re-encoding. | General filesystem chunking is a host experiment; do not confuse paths, content IDs, and disk locations. |
| Verification | A single exact-archive gate ties registered claims to fresh tests. The M92 package-ingress and native parity tests run on both NVMe sector sizes. M96 bundles the exact C++ runtime archives. [Continuous integration](docs/current-verification.md#continuous-integration) runs every registered check on each pull request and push to `main` that changes more than Markdown. | Second-host reproduction is met on the reference Debian toolchain ([receipt](evidence/native-build-cross-host.md)); other compilers and operating systems are unverified. CI is a regression signal, not a release verdict. |

The [M92 review](docs/history/native-broker-parity-m92.md) adds package and REPL parity to the brokered image. The M91 change is documented in [its milestone note](docs/history/native-broker-fs-m91.md);
its focused results are [bundled here](evidence/m91-native-broker-fs/verification.txt).
The full gate report travels separately and is valid for the exact archive
hash it names. M93 changes receipt retention, not the EidolonFS or receipt wire format. See [receipt retention and replay](docs/history/native-receipt-retention-m93.md).

**M103:** [Storage lineage](docs/history/eidolonfs-lineage-m103.md) ties native
receipts, broker scopes and drafts to their original history. Detected
loss starts a new lineage on the next publication. Restoring a complete
old image remains outside this guarantee.

**M95:** [Write-protected EFI and NVMe boots](docs/history/native-write-protection-m95.md) are now in the release gate.

**M96:** The [native C++ archives are bundled](docs/history/native-cxx-bundle-m96.md); the compiler and host headers are still separate inputs.

**M97:** [Native host-default isolation](docs/history/native-host-defaults-m97.md) compares normal and forced compiler builds in the release gate.

**Native file capabilities:** [Object-bound broker file grants](docs/native-file-capabilities.md):
- `eid-cap PATH` starts a restricted Luau session that can read one file by
  its object ID, with no path, package or journal authority;
- `eid-cap-rw PATH` lets that session stage one write to an existing `/work`
  file, published only by controller `commit`, together with a receipt
  bound to the object rather than its name.

Grants are boot-local and resolve the name once; renames and aliases do not
retarget them.

**M102:** [NVMe and HPET interrupts, crash dumps that survive the disk driver, frame owners](docs/history/nvme-irq-hpet-crash-m102.md):
- NVMe completions by MSI-X, with the filesystem waiting in `HLT`; the
  `storage.interrupts` setting returns to polling, and the same workload
  writes identical bytes both ways on both sector sizes;
- the HPET counter cross-checks the TSC. Timer 0 can wake timed waits only
  when it has a non-conflicting I/O APIC route. On the tested QEMU Q35
  profiles it is unrouted, and the local APIC timer wakes timed waits;
- crash dumps go through a dedicated NVMe queue pair, resetting the
  controller onto private queues if it is not ready, so a fault inside the
  disk driver still leaves a dump;
- dumps, and the `memory` command, summarize frame ownership by owner and
  state.

**M101:** [Interrupt-driven input, key events, settings, log-first output and crash dumps](docs/history/interrupts-settings-crash-m101.md):
- the MADT is parsed and validated, and the keyboard and COM1 are routed
  through the I/O APIC; an idle prompt sleeps in `HLT`, and polling remains
  the fallback;
- Luau programs can capture the keyboard and receive key events;
- typed system settings in `/system/settings` (`settings`, `set`, `unset`),
  fenced, published and audited in the log; the keyboard layout and log
  behaviour are settings;
- status lines are log entries first, rendered to serial and screen by the
  `log.console` level;
- a volume can reserve a raw crash area (feature `0x20`, in place when
  free); a kernel fault writes a dump there and the next boot imports it to
  `/system/crash`.

Settings exist at the system level only.

**M100:** [Receipt times, the kernel log and the local console](docs/history/time-logs-console-m100.md):
- commit receipts record when they were staged and report a lifecycle
  `state`; ledgers move to version 2 and version 1 is still read;
- one [lifecycle vocabulary](docs/lifecycle-states.md) for bindings,
  capabilities, services and operations, with host conformance tests over
  the existing epochs, leases, quarantine and receipts;
- a 256-entry kernel log of timed status lines with a boot identifier;
  `log`, `log save`, `log saved` and `log autosave` keep a bounded
  `/system/log`;
- a framebuffer text console that mirrors serial output, and a PS/2
  keyboard (US or UK layout) that drives the same line editor, so a Q35
  machine with a display is usable without the serial line.

**M99:** [Timestamps in EidolonFS](docs/history/eidolonfs-timestamps-m99.md):
- per-object created and modified times and per-generation publication
  times, behind an incompatible feature bit that older builds refuse;
- `timestamps enable` and `stat PATH` on the console, and `created` and
  `modified` in Luau's `fs.stat`;
- the trial kernels stamp their own publications from the real-time clock.

Times are a record, never an ordering source; 0 means unknown.

**M98:** [Kernel time and entropy](docs/history/native-time-entropy-m98.md):
- a PIT-calibrated monotonic clock;
- a validated UTC wall clock from the real-time clock, with dates past 2038;
- a health-tested RDSEED or RDRAND entropy source, bound to EidolonFS on
  every mount;
- the Luau `os` library;
- console commands `time`, `entropy`, `namespace enable` and `identity`.

Without a hardware source, random-ID creation is refused rather than
weakened.

**Console and display checkpoint:** [Serial echo, staged paste and Q35 display proof](docs/native-console-display-checkpoint.md)
adds visible command entry, bounded source staging, and an opt-in static framebuffer board.
M100 puts the console on the framebuffer and adds a PS/2 keyboard. A native graphics service, keyboard events for Luau, and source beyond 64 KiB are still open.

**Namespace prototype:** [Object identity and name bindings](docs/eidolonfs-namespace-prototype.md) are available in an explicitly activated trusted draft. The ordinary format stays unchanged until activation; the worker and broker APIs do not change. A separate
incompatible root mode provides random 128-bit identities. Since M98 they
work inside Eidolon: the trusted `namespace enable` command converts a
volume, and objects can then be created through the ordinary broker path. A volume left read-only by the recovery
quarantine (for example after a torn superblock write) can be made writable
again by accepting its surviving generation, with `efs-recover` on an image or
`efs_namespace_accept_surviving` in trusted code; see
[Recovery quarantine](docs/eidolonfs-namespace-prototype.md#recovery-quarantine).

**Next:** see [Now](#now). The longer-term order for storage and execution
authority is in the [roadmap](docs/current-roadmap.md), and systems beyond it
are in the [future systems plan](docs/future-systems-plan.md). Do not start
the deferred mapping and storage features simply because a particular Q35
test is green.
