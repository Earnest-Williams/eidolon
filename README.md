# EidolonOS

**No version is stable yet.** Milestones are development checkpoints, not
released builds. Until Earnest explicitly declares a stable point, nothing
in any version (disk formats, ledgers, wire codes, console commands, APIs)
constrains a later version. See
[no compatibility commitments yet](docs/current-verification.md#no-compatibility-commitments-yet).

**Start with [the project status](PROJECT-STATUS.md)** for the current system map,
[build and test guide](docs/current-verification.md), and [dependency-ordered roadmap](docs/current-roadmap.md).
The material below documents the original base seed and historical bring-up
paths; it is not a description of the current native Luau or broker defaults.

## Historical bring-up guide


**Durable filesystem pins and OS/storage boot pairing:** [Milestone 36](docs/history/eidolonfs-m36.md).

**Shared extents, scoped streaming and version handles:** [Milestone 35](docs/history/eidolonfs-m35.md).

**Native copy-on-write filesystem on NVMe:** [Milestone 34](docs/history/eidolonfs-m34.md).

**Removable x64 discovery and framebuffer handoff:** [Milestone 25](docs/history/removable-m25.md).

**Guest-generated native x86 code:** [Milestone 24](docs/history/native-xor-m24.md).

**Recipe-driven boot and FE310 planner:** [Milestone 23](docs/history/recipes-m23.md).

**Guest-driven generation loop:** [Milestone 22](docs/history/generations-m22.md).

**Portable program and hardware catalog:** [Milestone 21](docs/history/portable-m21.md).

**8-bit seeds:** [Intel 8008 and Zilog Z80](docs/history/eightbit-m20.md).

**Ternary seed:** [Setun-1958 from a two-zone tape](docs/history/setun.md).

**Burroughs seed:** [B5500 from a two-card deck](docs/history/b5500.md).

**VAX seed:** [VAX-11/780 from RP06 disk](docs/history/vax780.md).

**RISC-V seeds:** [SERV and VisionFive 2 / JH7110](docs/history/riscv-m16.md), plus
[ESP32-C3 and SiFive FE310](docs/history/rv32.md).

**ARM bring-up:** [Nintendo AGB](docs/history/agb.md),
[BeagleBone Black / AM3358](docs/history/am3358.md), and [original Pico / RP2040](docs/history/rp2040.md).
The x86-64 Q35 build below remains the main reference target.

A deliberately small x86-64 UEFI seed and native kernel entry point. The boot
test runs as a guest on QEMU Q35 under TCG, not on the host's boot disk.

The seed reads the UEFI memory map and exits boot services using the matching
map key. On success it switches to its own 32 KiB stack, disables interrupts,
and enters a separate kernel function. The kernel initializes COM1 directly and
prints a success record with the handoff attempt, the number of memory-map descriptors, and
the number of conventional pages read from the transferred map. Each kernel test variant is a single PE/COFF image containing both seed and
kernel, and still uses the mappings left by firmware. The dedicated M5
selector can load one of two such images from a trial disk.

## Build and test

Requirements: Clang with the Windows x64 target, LLD's `lld-link`, Make,
a host C11 compiler and a PE/COFF-capable GNU `objdump` for `make check`,
Python 3, QEMU system x86-64 with
TCG and Q35, and a matching x64 OVMF
firmware-code and variable-template pair. No compiler runtime, Rust target,
or host disk tooling is needed for the base firmware tests. On Fedora, the corresponding package names are
`clang lld gcc make binutils python3 qemu-system-x86-core edk2-ovmf`; on Debian use
`clang lld gcc make binutils python3 qemu-system-x86 ovmf`.

For the guest Luau target on Fedora add `gcc-c++ glibc-static
libstdc++-static`; the [guest shell guide](docs/history/guest-luau-m41.md)
covers the additional build and runtime assumptions.

```sh
make
make check
```

The VM defaults to a versioned `pc-q35-7.2` profile, one `qemu64` vCPU (the CPU dispatch suite uses `max`),
512 MiB RAM, no display or network, polled COM1, and modern VirtIO block.
Use `make check MACHINE=pc-q35-X.Y` if your QEMU build does not include the
default machine. The runner searches usual firmware locations; if needed,
set `OVMF_CODE` and `OVMF_VARS` to a matching pair. Firmware reads the EFI executable from a disposable QEMU-generated FAT
boot volume. The variable template itself is never edited: every test gets
its own copy. A plain `make` builds only the normal, discovery-only image.
Use `make check` to build and run the dedicated I/O fixtures as well.

## What the test suite verifies

`make check` runs host-side checks of reference-cell selection, composition and trial policy,
plus nine QEMU/OVMF handoff and discovery cases. The three handoff gates are normal boot, one
firmware-rejected memory-map key followed by recovery, and repeated rejection
that never reaches the kernel. The six additional PCI cases boot the
identical normal EFI separately through Q35's AHCI controller:

| Probe arrangement | Expected outcome |
| --- | --- |
| VirtIO block at `00:03.0` | Select the built-in block probe. |
| Same disk at `00:06.0`; VirtIO RNG at `00:03.0` | Ignore the same-vendor decoy; select the same block probe. |
| Same disk behind a PCIe root port at `01:00.0`; keep the RNG decoy | Follow the firmware-assigned secondary bus; select the same block probe. |
| Keep only the RNG decoy | Kernel completes PCI inventory and selects nothing. |
| Two modern block devices | Discover two bindings, but include the component once in the build plan. |
| Legacy-only VirtIO block device | Discover the endpoint but refuse to select the modern component. |

The kernel scans PCI segment 0 via Q35 config mechanism 1, follows
firmware-assigned bridges, and reads vendor/device IDs and the capability list.
Discovery writes to CF8 only to select a configuration register; it does
not write PCI configuration data or touch device registers. The
compatibility rule requires a modern VirtIO block ID and expected
configuration capability descriptors. The bus, slot, and function tell the
kernel where to look, not which cell to choose. This is not a unique disk ID,
a hardware fingerprint, or a security proof about the endpoint.

`virtio-blk-pci-modern-probe-v1` is a fixed reference descriptor compiled
into the image. Host fixtures cover matching, a same-vendor decoy, cyclic
capability lists, an undersized region, and a capability extending past the
config-space boundary. These are not compiled or cached hardware cells.

## CPU capability detection and AVX2 dispatch

After `ExitBootServices`, the kernel reports the guest's standard CPUID
ceiling, XSAVE, AVX, AVX2 and the XCR0 state-component mask. A normal boot
only inventories these capabilities. Its discovery and recovery paths have
no AVX opcodes and do not change XCR0. These diagnostics are separate from
the canonical PCI build plan. The host assembler below combines the two;
there is not yet an in-guest self-build or JIT.

`make check-cpu` runs four disposable QEMU/OVMF boots:

| Guest / kernel policy | Verified action |
| --- | --- |
| `max,-avx2`, setup allowed | No AVX2 advertised; scalar fallback. |
| `max`, setup disabled | AVX2 advertised but kernel did not take ownership of vector state; scalar fallback. |
| `max`, setup allowed | Kernel enables and reads back XMM/YMM state before running three 256-bit integer XOR blocks and a scalar tail. |
| `max`, normal image | CPU inventory only; no fixture setup or dispatch. |

The enabled fixture guards XGETBV with CPUID.OSXSAVE and restores the saved
CR4 and XCR0 configuration before continuing. The host checks all 103
unaligned result bytes and two boundary canaries against an independent
reference. It also checks that the specialized object and linked images
contain `vpxor` on a YMM register, and disassembles baseline, fixture
control, selector, and trial objects to reject accidental AVX instructions.
This is a single-vCPU boot test with interrupts disabled. It does not
verify physical hardware, benchmark AVX2, or provide vector-state context
switching for future tasks.

## CPU-directed build and trial recovery

`make check-catalog` boots the baseline discovery image, then passes each
completed CPU/PCI inventory to the host assembler. The standalone command
is `python3 tools/assemble_catalog.py serial.log --out build/from-discovery`
from the source root with Clang and LLD available. It accepts only the
canonical modern VirtIO trial profile, not arbitrary cells or flags. It
selects the baseline or the isolated AVX2 object build and writes a
canonical recipe and a manifest with the requirements, recipe SHA-256 and
resulting PE SHA-256. AES, vendor and model names are not requirements for
this component. This is host-driven catalog assembly, not in-guest
compilation or a driver loader.

The two-slot test harness prepares a fixed selector with pins for both the
exact linked EFI artifacts and their paired state records. Slot 0 is the
baseline recovery image; slot 1 always requires AVX, AVX2, XSAVE and
hardware support for XMM/YMM state. The selector checks the pins and CPUID
before firmware `LoadImage`. The candidate checks actual register setup,
executes and verifies the AVX2 routine, and restores the setup before it
can report health. These are separate hardware and runtime gates.

The acceptance suite boots Haswell with and without AVX2, Haswell with AES
masked, Broadwell and Ivy Bridge. It compares independently assembled
recipes and PEs, then reboots the same disposable trial disk with changing
CPU models. An incompatible pending trial is not consumed. If AVX2
disappears after a healthy trial, that trial cannot be promoted. Broadwell
can use the exact Haswell-selected candidate, while Ivy Bridge can still
boot the pinned baseline after promotion without changing the disk.
A different valid-sized PE with a matching replacement journal digest
cannot substitute for the pinned candidate. The fixture relies on a
trusted selector and host assembler; it is not a general signing,
installation or recovery system. No physical CPU or context-switch test
is implied.

## Learning which code to generate

`make check-tune` exercises a small host-guided experiment, not a
processor-model table. The portable specification is bytewise XOR of two
disjoint source buffers into a disjoint destination. From guest CPUID,
the host generates a bounded set of native routines by changing lane
width and loop unroll. The available widths are byte, 64-bit integer and
256-bit AVX2; the last is excluded unless the CPU reports its required
state support. Clang assembles the emitted code. The Skylake profile name
is only in the QEMU test harness, never in the generation rules.

The boot fixture disassembles the generated objects/PEs, checks held-out
inputs and output canaries in a fresh guest, and independently verifies a
digest on the host. It measures five repetitions of both short (23-byte)
and bulk (8,191-byte) workloads per candidate. The decision uses separated
measurement ranges, a minimum 5% advantage and projected repeat usage
to repay measurement cost; tests cover overlap, tie, budget and lack of
payback. Timings use QEMU TCG instruction counting, **not real CPU
performance estimates**. Host build time is not part of the payoff model.

The cache binds the exact selected EFI digest to the workload, observed
CPU, firmware, emulator and code versions. Each workload gets its own
choice. A fresh replay runs only the selected workload, with no compile,
benchmark or reselection, and checks the output. See for example:

```sh
python3 tools/check_tune.py --machine pc-q35-7.2 --build-dir build --replay-only short
```

The replay command requires the original QEMU/OVMF test environment and a
cache produced by `make check-tune`. A modified artifact is refused by
the host; an AVX2 image replayed in a guest with AVX2 hidden refuses the
routine before executing it, and the scalar fixture still boots. The
read-only Q35 [fw_cfg fixture option](https://www.qemu.org/docs/master/specs/fw_cfg.html)
sets train/replay mode without changing the chosen binary. This is an
early-boot learning experiment, not a general compiler, production
executable cache, runtime scheduler or physical benchmark. The existing
catalog trial remains an independent regression, not the loader for
these tuning PEs.

## VirtIO block fixture

Separate `io` and `io-reopen` images boot from AHCI. They may initialize
only a modern VirtIO block endpoint at `00:06.0`, and only a disposable,
explicitly labeled 1 MiB fixture is eligible for a write. The normal
`boot`, `retry`, and `reject` images never run block I/O. The fixture path
uses firmware-assigned MMIO addresses, a single 8-entry polled split queue,
one request at a time, and a bounded timeout. It handles the modern
version, read-only and flush features and resets the device when done.
The device reads or writes the reserved buffers via DMA, using the Q35
reference guest's inherited identity address mapping.

`make check` also runs six block cases:

| Case | Expected outcome |
| --- | --- |
| Write | Read the label and initial sector, write a sentinel to LBA 8, complete FLUSH, and read the sector back nine times into a poisoned buffer. This wraps the queue slots. An out-of-range read request is refused. The host checks every byte: only LBA 8 changes. |
| Reopen | A fresh QEMU process attaches the very same raw disk read-only. The guest reads the label and sentinel; no write. |
| Read-only | Guest reads the fresh fixture, declines to enqueue the attempted write, and leaves the entire backing image unchanged. |
| Wrong label | Read one sector, refuse subsequent I/O, and leave the backing image unchanged. |
| Wrong slot | Find the block device through PCI discovery but never initialize it; the backing image is unchanged. |
| Absent | Boot still succeeds; no block queue starts. |

The checked image is a normal raw file with a flush-respecting QEMU
`cache=writeback` backend, not an ephemeral drive snapshot. This proves
persistence across closing and reopening this QEMU process. Serial logs from
a run are under `build/serial/`.

## Deliberately not implemented

This is not a full PCIe or block driver. It assumes the single-CPU Q35
reference profile, a firmware-configured PCI segment and known emulated
device layout. There is no ECAM, hotplug, SMP, kernel-owned page tables,
IOMMU isolation, interrupts, multi-request queuing, generic DMA allocator,
filesystem, built or loaded cells, agentmode, or self-build. Paired boot rollback is
only present in the dedicated M5 fixture. Do not run the fixture images against a physical disk.

**Next:** consume the hardware build plan to assemble a candidate from a
versioned component catalog, then try that candidate through the existing
boot selector and watchdog.

## Durable storage

The [M33 fixture](docs/history/durable-storage-m33.md) cold-boots a saved OS update,
loads and runs a separate named program, and recovers the previous pair
after interruptions on both VirtIO and native NVMe in QEMU.

## Native scripting and CLI

The [scripting runtime decision](docs/scripting-runtime.md) proposes an
embeddable Luau CLI/REPL with optional native code in userspace. POSIX/Bash
compatibility and portable WASM cells remain separate. This is a design,
not part of the Q35 boot image.

## Filesystem architecture

The [filesystem decision](docs/filesystem.md) records the separate user
and agent namespaces, snapshot-backed writes, immutable cache objects, and
candidate durable layout. It is design work, not part of the boot image or
a dependency of the first VirtIO block tests.

References: [UEFI system table ABI](https://uefi.org/specs/UEFI/2.11/04_EFI_System_Table.html),
[UEFI boot services](https://uefi.org/specs/UEFI/2.11/07_Services_Boot_Services.html),
[QEMU invocation](https://www.qemu.org/docs/master/system/invocation.html),
[OVMF](https://github.com/tianocore/edk2/blob/master/OvmfPkg/README),
[Q35 PCI host](https://github.com/qemu/qemu/blob/v10.0.0/hw/pci-host/q35.c), and
[VirtIO 1.3](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html).

## Two-generation recovery fixture

The dedicated `txn` and `txn-recover` EFI images use a second, independently
labeled disposable raw-disk fixture. The normal discovery image still does not
issue block requests. Two alternating slots each contain one payload sector
and a generation record. A publish writes and flushes the payload, then
writes and flushes the generation record before acknowledging. Recovery
validates the CRC32C of the record and the referenced data, checks that the
generation and slot agree, and selects the newest complete generation.

The harness boots a fresh QEMU process against the same raw image after
killing the writer at three explicit phase boundaries. It independently
checks every byte of the backing image and checks the guest's recovered
generation and payload digest. It also verifies three acknowledged commits
(including reuse of a slot), separately corrupted roots and payloads, and
injects first and second flush failures with QEMU `blkdebug`. A failed or
unacknowledged final flush may leave old or new complete state; an
acknowledged publish must leave new state. When both root records have
data but neither is valid, the writer refuses to initialize over them.

This tests guest/VM process interruption and injected I/O errors. It does
not cut power to the host or emulator storage; host caches can survive
QEMU's termination. The two-slot sectors are a temporary protocol, not
Eidolon's filesystem format. The M4 transaction fixture itself does not
select a kernel image.

References: [VirtIO block operation](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html) and
[QEMU block I/O error injection](https://www.qemu.org/docs/master/devel/testing/blkdebug.html).


## Paired kernel/state boot trial

The dedicated `trial-selector` EFI image boots from AHCI and locates an
explicitly labeled 1 MiB modern VirtIO fixture. It hashes and loads a
distinct old or new kernel binary, with its pinned state generation and
SHA-256 digest. After `ExitBootServices`, the kernel independently reads and
hashes that state through the native VirtIO driver. The selector journals
and flushes the attempt before launching the candidate. It recognizes health
only for the exact attempt, image and state, and durably promotes both at
once. A damaged or missing consume record cannot rearm the trial.

The harness kills the candidate before its health write, then verifies that
the next QEMU process booting the **same unchanged raw disk** runs the old
kernel and reads the old state. It also exercises stale health, injected
consume failure, mismatched payload/image bytes, firmware rejection of an
invalid image, and a healthy promotion that survives another reboot with
the health record removed. See the [protocol and limits](docs/boot-trial.md).

## Trial watchdog

In the dedicated fixture the stable selector can arm Q35's emulated
6300ESB watchdog before transferring control to a trial kernel. A purposely
hung candidate never reaches the storage driver; the watchdog itself resets
the running VM, and the old kernel and data boot. The normal EFI image
does not touch the watchdog. See [scope and acceptance](docs/watchdog.md).

## Hardware composition

The discovery kernel now emits a deterministic logical build plan plus a
separate device inventory and binding list. Changing PCI slot or bridge
topology does not change the build recipe. See
[the format and limits](docs/composition.md).

## Experimental driver synthesis

A separate lab learns one loopback operation without being given its
register layout, generates a driver, and verifies the generated code in
Eidolon after firmware handoff for two different layouts. See
[the experiment and boundaries](docs/driver-lab.md).

## EidolonFS and boot recovery

EidolonFS uses copy-on-write snapshots over native NVMe, with scoped
object access, unpublished streaming writes, and versioned storage bound
to boot trials. [M36](docs/history/eidolonfs-m36.md) demonstrates paired boot and
rollback. [M37](docs/history/eidolonfs-m37.md) adds explicit recycling of orphan
archive slots while protecting both boot journal records.

## Luau shell (host prototype)

[M38](docs/history/eidolon-shell-m38.md) adds a Linux `eid` CLI and REPL: run typed
Luau, store and run scripts from EidolonFS, and preview changes by default.
Publication requires explicit controller approval. The interpreter still
runs on Linux; a QEMU guest verifies the resulting image over native NVMe.

## Guest worker and storage publication

[M39](docs/history/guest-worker-m39.md) adds the isolated serial C worker in
Eidolon itself. QEMU verifies that a worker killed after sealing cannot
publish and that controller-approved changes survive reboot. Guest
Luau remains the next step.

## Native guest Luau

[M40](docs/history/guest-luau-m40.md) compiles and runs Luau in isolated
Eidolon userspace and reloads stored source after reboot.
[Project overview and status](PROJECT-STATUS.md).

## Guest REPL and larger writes

[M41](docs/history/guest-luau-m41.md) adds per-command budgets, bounded multiline
input, more useful fault diagnostics and offset writes.

## Versioned packages

[M42](docs/history/eidolon-packages-m42.md) adds a controller-verified package
inbox, atomic catalog publication, retained versions and catalog-only
guest imports.

## Checked package activation

[M43](docs/history/eidolon-package-health-m43.md) tests the exact proposed
catalog with a bounded read-only worker before publishing an upgrade
or rollback. `install-checked` and `activate-checked` can run an
existing consumer against the candidate without switching the live catalog.

## Restartable storage broker

[M44](docs/history/restartable-storage-broker-m44.md) is a separate Q35 profile
that keeps a client running while replacing its ring-3 storage broker,
and distinguishes an abandoned draft from a committed operation with
a lost reply.

## Scoped files across broker restarts

[M45](docs/history/restartable-file-broker-m45.md) puts scoped EidolonFS file
operations through the restartable broker. Appending and recording the
original receipt are one durable publication, so exact replay does not
append twice.

## Multi-client file broker

[M46](docs/history/multi-client-file-broker-m46.md) interleaves two isolated
clients of the same broker. Broker epochs, client task lifetimes, and
durable operation identities are tracked separately.

## Raw package object index

[M47](docs/history/raw-package-objects-m47.md) shares installed package
payloads by their decoded SHA-256 and atomically publishes references
through the existing EidolonFS engine.

## Bounded object codecs

[M48](docs/history/bounded-object-codecs-m48.md) verifies raw, zero and LZ4
objects by their decoded identity, with a separate time-bounded
decoder task for zero and LZ4.


## Transactional object re-encoding

[M49](docs/history/transactional-object-recode-m49.md) atomically replaces a
package object's verified encoding while an already-open reader can
finish from the old allocation. The package ID and manifest are
unchanged. The pilot is operator-driven, with no automatic codec policy.


## Luau compatibility personality

[M50](docs/history/ring3-luau-personality-m50.md) moves Linux startup and syscall
interpretation out of the supervisor and into the Luau ring-3 sandbox.
The supervisor still enforces memory protection and storage authority.
The current Luau executable remains statically linked against glibc.


## Package-local Luau modules

[M51](docs/history/package-local-modules-m51.md) adds package-relative
`require("./helper.luau")` for manifest-listed sibling modules.
Checked installs and activation validate the same catalog view that
the controller will publish.


## Exact package dependency versions

[M52](docs/history/exact-package-dependencies-m52.md) binds declared Luau
dependencies to exact versions and manifest SHA-256 digests. Legacy
packages continue to resolve dependencies through the active catalog.


## Package inspection

[M53](docs/history/package-inspection-m53.md) adds read-only `pkg list`,
`pkg show NAME VERSION` and `pkg why NAME VERSION` to the serial
controller. Refused removals can identify the installed blocker.


## Native executable ABI

[M54](docs/history/native-executable-abi-m54.md) brings up a freestanding
ring-3 executable with no Linux personality. It provides a tested
foundation for the native Luau port; the existing Luau build is
unchanged.


[M54.2](docs/history/native-abi-performance-m54.2.md) reduces startup and
anonymous mapping work while verifying all newly exposed bytes.


## Native Luau VM

[M55](docs/history/native-luau-vm-m55.md) runs real Luau bytecode in ring 3
without glibc or the Linux compatibility layer. It is a trusted-fixture
profile, not yet the native source compiler or full Luau shell.


## Native Luau source compiler

[M56](docs/history/native-luau-source-m56.md) compiles typed and scoped stored
source in the native guest, with interpreter-only execution.


[M56.1](docs/history/native-luau-compiler-fuzz-m56.1.md) adds deterministic,
bounded differential compiler testing and fixes native C23 binary
number-conversion parity.

[M56.2](docs/history/native-luau-compiler-stress-m56.2.md) expands the compiler
campaign to generated programs and source and compiler limits on both
Q35 NVMe sector sizes.

[M57](docs/history/native-luau-repl-m57.md) adds a stateful native REPL, multiline
input, and scoped filesystem editing and cold runs of published scripts.

[M58](docs/history/native-luau-packages-m58.md) moves package imports and checked
activation to the native Luau guest, reusing exact manifest pins and the
existing object pool.

[M59](docs/history/native-package-gate-m59.md) verifies package-disk interoperability
and adds the resumable `check-native-package-gate` release check.

[M60](docs/history/shared-luau-package-loader-m60.md) shares the Luau package
loader between the native and compatibility guests.

[M61](docs/history/recovery-and-repl-m61.md) fences filesystem recovery before exposing
a mount and aligns hosted and compatibility Luau REPL bindings. See
[the project overview and progress](PROJECT-STATUS.md) for the full status.

[M62](docs/history/broker-budgets-m62.md) keeps broker CPU and trap budgets across
worker entries and isolates client stops in the multi-client supervisor.

[M63](docs/history/broker-recovery-m63.md) resolves uncertain broker writes through
fenced receipt lookup, without automatically replaying the mutation.

[M64](docs/history/empty-luau-helpers-m64.md) lets both Luau package profiles load
verified empty helpers without allowing empty package entries.

[M65](docs/history/verified-package-reads-m65.md) verifies a Luau package payload once
per import transfer rather than once per 4 KiB reply.

[M66](docs/history/profile-aware-package-health-m66.md) identifies the runtime in
package health results and lets a checked command require a specific profile.

[M67](docs/history/native-build-reproduction-m67.md) adds a fresh native Luau build
receipt and artifact comparison, verified on one build host.

[M68](docs/history/explicit-luau-package-access-m68.md) removes ambient filesystem
access from imported Luau packages in both runtime profiles.

[M69](docs/history/efs-chunking-study-m69.md) compares fixed and content-defined
chunking for the future general EidolonFS object pool.

[M70](docs/history/file-manifest-pool-m70.md) adds an opt-in host prototype for
immutable file manifests and shared chunks.

[M71](docs/history/file-manifest-stress-m71.md) stress-tests the host manifest pool
and fixes incomplete destination writes.

[M72](docs/history/nvme-reset-m72.md) recovers the Q35 NVMe controller after
quarantine and remounts through the broker's durability fence.

[M73](docs/history/nvme-reset-hardening-m73.md) verifies PCI configuration before
reset and tests failures after controller reset but before broker restart.

[M74](docs/history/frame-pool-m74.md) demonstrates seed-owned frame leases,
bounded reclamation and modeled DMA quarantine in a dedicated Q35 profile.

[M75](docs/history/frame-budgets-m75.md) adds backed per-owner frame reservations,
atomic batch allocation and accounting through reclamation.

[M76](docs/history/frame-delegation-m76.md) adds bounded budget trees with
ancestor limits and returns a retired child's delegation after scrubbing.

[M77](docs/history/frame-loans-m77.md) adds read-only page loans with a separate
borrower-owned output in the dedicated Q35 frame-pool profile.

[M78](docs/history/luau-memory-m78.md) measures the existing native Luau arenas in
an opt-in Q35 profile before changing allocator or backing policy.

[M79](docs/history/luau-demand-backing-m79.md) adds an opt-in Q35 profile that
backs the same native Luau arenas with memory as needed and returns it
to the seed's bounded page pool.

[M80](docs/history/luau-backing-spans-m80.md) removes the contiguous physical
memory requirement from that pool. A Q35 test profile forces the
native Luau workloads to use separate physical spans.

[M81](docs/history/seed-allocator-m81.md) replaces the eight-frame implementation
with a shared-run frame allocator and exercises 5,120 actual firmware
frames, hierarchical budgets, and a protected recovery reserve in Q35.

[M82](docs/history/luau-seed-ownership-m82.md) switches default native Luau to
the seed allocator, with on-demand arena backing and an explicit,
renewable per-worker frame budget.

[M83](docs/history/efs-write-protection-m83.md) adds a dedicated filesystem
acceptance test for durable read-only mounts and failed writable fences.

[M84](docs/history/release-gate-m84.md) adds an archive-based release check that
requires a terminal result for each mapped test profile and refuses
full certification while the register has uncovered claims.

[M85](docs/history/exact-frame-reclaim-m85.md) makes arena teardown reclaim
specific retired leases rather than sweeping the whole allocator.

[M86](docs/history/batch-frame-reclaim-m86.md) adds an all-or-nothing scrub
for a named owner's group of retired frame leases.

[M87](docs/history/seed-backed-storage-m87.md) brings default native Luau's NVMe
buffers and the multi-client broker's stacks and mailboxes under the
seed allocator. The Q35 reset matrix checks lease quarantine and return.

[M88](docs/history/storage-lease-review-m88.md) fixes broker service retirement
and validates backing when a closed root reservation is renewed.

[M89](docs/history/broker-endpoint-m89.md) separates the restartable broker's
resident request endpoint from its standalone console as the first
step toward a native Luau caller.
