# EidolonOS: M99 timestamps in EidolonFS

**Reference:** 30 November 2026, x86-64 UEFI, single-vCPU QEMU Q35 under TCG.
Eidolon is an experimental operating-system seed. It boots its own kernel,
selects supported bindings from discovered hardware, runs a native Luau shell
in ring 3, and persists explicitly approved changes on EidolonFS over NVMe.
This is not yet a general-purpose OS or a real-hardware compatibility claim.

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

## Read this first

- [Architecture and failure boundaries](docs/current-architecture.md)
- [Storage, NVMe, packages, and recovery](docs/current-storage.md)
- [Native Luau, memory, and broker](docs/current-runtime.md)
- [Hardware discovery, adaptation, and ports](docs/current-hardware.md)
- [Building, testing, and reading the evidence](docs/current-verification.md)
- [Decisions and next steps, in dependency order](docs/current-roadmap.md)
- [Historical milestone overview through M89](docs/milestone-history-through-m89.md)

**Labels used here:** *Default* means active in the named reference image,
not necessarily built by bare `make`. *Opt-in* means a separate selectable
image or build option. *Experiment* means it does not establish a production
contract. *Planned* means not delivered. Evidence is specific to the
machine, image, and failure cases named.

| System | What is available now | Main gap |
| --- | --- | --- |
| UEFI seed and boot | Default bring-up image exits firmware, transfers a bounded handoff, inventories the machine, and emits a composition plan. Separate selector images exercise boot trials and paired rollback. | No unified installer or general signed update/recovery system. |
| Hardware and code adaptation | x64 CPU/PCI discovery, read-only/reference peripheral probes, safe candidate recipes, and separate architecture experiments. | No arbitrary driver synthesis, generic hotplug, or physical certification. |
| Memory | Q35 frame ownership, limits/reservations/delegation, 16 recovery frames, default on-demand native arenas, leased Luau executable and user stack pages, DMA quarantine, and leased broker task memory. | Not all fixed objects or legacy profiles use the pool. No SMP or IOMMU claim. |
| Native shell | Ring-3 Luau source compiler, interpreter, REPL, stored source and package loading; the `os` library over kernel clocks (M98). | No JIT, general process ABI, POSIX shell or pipeline system. |
| Storage | Resident 4 KiB CoW EidolonFS, scoped drafts, explicit controller publication, pins, streamed unpublished objects, and native NVMe recovery. | A bounded prototype, not a general-purpose VFS, native content-chunked filesystem, or GPU mapping stack. |
| Broker | Standalone counter/scoped/multi-client variants; M90 opt-in journal; M91 opt-in ordinary `fs` dispatch with controller receipts; M92 brokers Luau package lookup and source reads; M93 rotates ordinary commit receipts without admitting old IDs; M94 makes this the default native path. | Direct storage remains an explicit diagnostic fallback. Controller package commands are fenced but keep their own publication protocol. |
| Software and content | Versioned packages, explicit access, exact module dependencies, whole-payload sharing, bounded decoders, and transactional re-encoding. | General filesystem chunking is a host experiment; do not confuse paths, content IDs, and disk locations. |
| Verification | A single exact-archive gate ties registered claims to fresh tests. The M92 package-ingress and native parity tests run on both NVMe sector sizes. M96 bundles the exact C++ runtime archives. [Continuous integration](docs/current-verification.md#continuous-integration) runs every registered check on each pull request and push to `main` that changes more than Markdown. | Second-host reproduction is met on the reference Debian toolchain ([receipt](evidence/native-build-cross-host.md)); other compilers and operating systems are unverified. CI is a regression signal, not a release verdict. |

The [M92 review](docs/native-broker-parity-m92.md) adds package and REPL parity to the brokered image. The M91 change is documented in [its milestone note](docs/native-broker-fs-m91.md);
its focused results are [bundled here](evidence/m91-native-broker-fs/verification.txt).
The full gate report travels separately and is valid for the exact archive
hash it names. M93 changes receipt retention, not the EidolonFS or receipt wire format. See [receipt retention and replay](docs/native-receipt-retention-m93.md).

**M95:** [Write-protected EFI and NVMe boots](docs/native-write-protection-m95.md) are now in the release gate.

**M96:** The [native C++ archives are bundled](docs/native-cxx-bundle-m96.md); the compiler and host headers are still separate inputs.

**M97:** [Native host-default isolation](docs/native-host-defaults-m97.md) compares normal and forced compiler builds in the release gate.

**Native file capabilities:** [Object-bound broker file grants](docs/native-file-capabilities.md):
- `eid-cap PATH` starts a restricted Luau session that can read one file by
  its object ID, with no path, package or journal authority;
- `eid-cap-rw PATH` lets that session stage one write to an existing `/work`
  file, published only by controller `commit`, together with a receipt
  bound to the object rather than its name.

Grants are boot-local and resolve the name once; renames and aliases do not
retarget them.

**M99:** [Timestamps in EidolonFS](docs/eidolonfs-timestamps-m99.md):
- per-object created and modified times and per-generation publication
  times, behind an incompatible feature bit that older builds refuse;
- `timestamps enable` and `stat PATH` on the console, and `created` and
  `modified` in Luau's `fs.stat`;
- the trial kernels stamp their own publications from the real-time clock.

Times are a record, never an ordering source; 0 means unknown.

**M98:** [Kernel time and entropy](docs/native-time-entropy-m98.md):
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
A native graphics service, keyboard events for Luau, and source beyond 64 KiB are still open.

**Namespace prototype:** [Object identity and name bindings](docs/eidolonfs-namespace-prototype.md) are available in an explicitly activated trusted draft. The ordinary format stays unchanged until activation; the worker and broker APIs do not change. A separate
incompatible root mode provides random 128-bit identities. Since M98 they
work inside Eidolon: the trusted `namespace enable` command converts a
volume, and objects can then be created through the ordinary broker path. A volume left read-only by the recovery
quarantine (for example after a torn superblock write) can be made writable
again by accepting its surviving generation, with `efs-recover` on an image or
`efs_namespace_accept_surviving` in trusted code; see
[Recovery quarantine](docs/eidolonfs-namespace-prototype.md#recovery-quarantine).

**Next:** Native REPL, package parity, receipt rollover and fallback boot are all in the release gate. See [M94 promotion](docs/native-broker-default-m94.md). The build-evidence gate is met on the reference Debian toolchain, so the open gate is expanding storage and execution authority, in this order: capability-based broker file operations as the [namespace design](docs/eidolonfs-namespace-design.md) specifies, then writable copy-on-write workspaces. The native entropy source that came first in this list arrived in M98. The first capability operations have landed, as [single-file grants](docs/native-file-capabilities.md); creation, directories, multi-operation drafts, delegation and durable grants remain. See the [roadmap](docs/current-roadmap.md). Systems beyond it are planned in the [future systems plan](docs/future-systems-plan.md). Do not start the deferred mapping and storage
features simply because a particular Q35 test is green.
