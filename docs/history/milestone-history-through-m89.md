# EidolonOS: project overview and progress

**Status: M89, 27 November 2026.** Eidolon boots in QEMU into its own
kernel, mounts its own filesystem over native NVMe, and runs Luau source
in isolated guest userspace. A script can save data through a scoped
storage service; only the kernel controller can publish that draft.
The result can survive a reboot and be reopened and used by the next
guest. This is a verified Q35 prototype, not a general-purpose OS.

## What the project is for

Eidolon is an experimental OS for an agent-controlled computer. The
idea is to start from the same small seed, learn enough about an
unfamiliar machine to choose working hardware bindings, and retain
verified improvements without losing a way back. For day-to-day
work it aims to give people and agents a programmable shell, durable
software storage, and fast, disposable workspaces that cannot publish
changes by accident.

Three rules organise the work: use actual device operations to verify
a binding; keep generation changes reversible; separate the code
doing the work from the controller that grants authority to make
changes permanent.

## Progress by area

| Area | What has been demonstrated | What is not established |
| --- | --- | --- |
| Boot and adaptation | Post-UEFI x64 kernel, hardware inventory and structured build plans; seed-driven successor/rollback trials; some learned or generated operations verified against independent checks in emulation. | No arbitrary driver generation, comprehensive real-hardware detection, or physical-machine validation. |
| Peripherals | ARM VirtIO MMIO/PCI block and RNG requests with a bounded runtime descriptor compiler; xHCI descriptor enumeration and selected USB class fixtures. Q35 native NVMe reads, writes and flushes. | No claim of broad PCI/USB coverage, GPU support, or that QEMU models real SSD timing, caches or wear. |
| EidolonFS | Original 4 KiB CoW format, extent metadata, RAM drafts, scoped handles, and bounded unpublished streaming. Cold mounts and interrupted-publication tests on emulated NVMe. | No POSIX completeness, real model-weight mmap/GPU zero copy, or general large-volume production format. |
| Recovery and retention | M36 binds exact OS and archived filesystem revisions for a boot trial; watchdog failure selected the old pair. M37 adds explicit opt-in orphan pin recycling and protects both boot journal records. | No automatic collection, signed installer, general recovery from confirmed-image corruption, or automatic multi-host upgrades. |
| Programmable shell | M38 delivered Linux-hosted Luau. M39 proved a real isolated guest C worker, protected memory and kernel-only publication. M40 runs the actual Luau compiler and interpreter in that guest, with source read from EidolonFS after reboot. | No JIT, external program pipelines, general ELF execution, or complete libc compatibility. The first package layer is described below. |

## M40 acceptance

- Start `eid` from the Eidolon serial controller, type Luau with a
  type annotation and Luau-specific compound assignment, see it run.
- Save a source file through the guest; seal, exit, and have the controller
  commit it. Reboot from unchanged boot media; load and compile that
  persisted source in a new worker. Repeat from a fresh QEMU process and
  independently inspect the exact file bytes and derived output.
- Confirm that a scope violation, uncaught script/compiler error,
  allocation failure, or CPU timeout does not publish. Compare the disk
  itself, not only the shell's status.

See [M40 build and usage](guest-luau-m40.md),
[M39 isolation](guest-worker-m39.md),
[M36 paired rollback](eidolonfs-m36.md),
[M37 archive reuse](eidolonfs-m37.md), and
[the test evidence](../../evidence/m40-guest-luau/verification.txt).
The ZIP is a source delivery; the boot image is built locally.

## M41: fixes from interactive testing

The REPL renews its budgets on each input instead of wearing out as a
session runs. Very large output and slow Luau scripts give a recoverable
error at the prompt; uncaught errors still block publication. The guest
has a 1 MiB guarded stack. Multiline input and bounded offset writes
let the guest create and rerun scripts larger than 4 KiB without relaxing
controller authority. See [M41 changes and tests](guest-luau-m41.md)
and [verification](../../evidence/m41-repl/verification.txt).

## M42: Versioned packages

The guest now stages packages in an inbox. The controller verifies all
declared hashes and publishes immutable versioned files and the active
catalog in one filesystem generation. Guest require loads only active
entries from that catalog. A bad payload leaves the previous version
runnable, and the controller can explicitly reselect a retained
installation. See [M42 usage and evidence](eidolon-packages-m42.md).

## M43: Checked package activation

The controller can test an upgrade or rollback before making it active.
A fresh read-only Luau worker sees the exact proposed package catalog,
so it can run an existing consumer against the candidate. A failed
health check discards the draft; a pass lets the controller publish that
same draft. The unchecked commands remain available for manual use.
See [M43 usage and guarantees](eidolon-package-health-m43.md)
and [verification](../../evidence/m43-package-health/verification.txt).

## M44: Restartable storage broker

On Q35, a ring-3 client survives faults and replacement of a separate
ring-3 broker while the seed, NVMe and EidolonFS stay resident. An old
handle is refused after a switch. A counter write and its receipt share
one durable publication, so the same client can distinguish a death
before commit from a lost reply after commit without reapplying the
update. A candidate with a bad read is rejected without taking the
working broker out of service. See the
[M44 guide](restartable-storage-broker-m44.md) and [test evidence](../../evidence/m44-storage-broker/verification.txt).

## M45: Scoped files across broker restarts

The same Q35 endpoint now opens, reads, stats and appends real EidolonFS
files under a scoped directory. A file append and its receipt publish
together. An exact retry does not append again; reusing the ID for
other bytes or another file fails. The tests cover a cross-page append,
stale handles, refused scope escapes, failed broker replacement, and
replay after cold boot. See the [M45 guide](restartable-file-broker-m45.md)
and [test evidence](../../evidence/m45-file-broker/verification.txt).

## M46: Independent clients on a shared broker

Two live ring-3 clients use the same relative filename and numeric
request ID without sharing file authority or receipts. A broker crash
makes old handles stale without restarting the clients. The resident
supervisor can restart a client in its existing namespace or advance
it to a new durable namespace. Cold tests verify both files and
receipts, including refusal rather than unsafe eviction when one
client's ledger fills. See the [M46 guide](multi-client-file-broker-m46.md)
and [test evidence](../../evidence/m46-multi-client-broker/verification.txt).

## M47: Raw content-addressed package payloads

Two installed package versions can share one stored payload under its
decoded SHA-256. The contents index, version references and active
catalog publish in one EidolonFS transaction. Both versions run after
a cold boot; retiring the inactive version leaves the survivor and
its shared payload intact. The legacy package image and EidolonFS
format are unchanged. See the [M47 guide](raw-package-objects-m47.md)
and [test evidence](../../evidence/m47-raw-package-objects/verification.txt).

## M48: Bounded object decoders

The package object pool reads raw, zero and independent LZ4 blocks
under the same decoded identity. Zero and LZ4 run in a separate
ring-3 worker. The resident part checks the exact decoded length and
SHA-256 before returning bytes. Both NVMe geometries exercised
invalid length, oversized expansion, incorrect hash and decoder
timeout. The same Luau session can retry after a codec timeout.
See [M48](bounded-object-codecs-m48.md) and
[test evidence](../../evidence/m48-object-codecs/verification.txt).

## M49: Transactional object re-encoding

A trusted operator can publish a replacement encoding without changing
the content ID, package manifest, or catalog. The candidate must pass
the existing bounded decoder, exact length check and SHA-256 before
publication. Fresh readers get the new encoding; a reader paused after
the old header reads the remaining bytes from its original allocation
even after two further commits displace its generation from both normal
recovery roots. Cold boots recover the expected version on both sides
of publication on both emulated NVMe sector sizes.
See [M49](transactional-object-recode-m49.md) and
[test evidence](../../evidence/m49-object-recode/verification.txt).

## M50: Luau's compatibility runtime moves to ring 3

Luau's compiler, VM and shell were already unprivileged. The remaining
Linux ABI shim and startup-stack construction now run in ring 3 too,
inside the Luau sandbox. The supervisor delivers generic exceptions,
checks memory mappings, sets up bounded console and storage access,
enforces deadlines, and retains exclusive publication authority.
The checked-package and codec workflows continue to run in QEMU.
See the [M50 guide](ring3-luau-personality-m50.md) and
[test evidence](../../evidence/m50-ring3-luau/verification.txt).

## M51: Multi-file Luau packages

A Luau package can load another manifest-listed source file in its
installed version using `require("./helper.luau")`. Nested imports,
module-local globals and caching work in the normal REPL and during
checked install and rollback. M51 uses the existing package format.
See the [M51 guide](package-local-modules-m51.md) and
[test evidence](../../evidence/m51-package-modules/verification.txt).

## M52: Exact dependency versions

With EIDPKG2, a Luau package pins dependencies by version and manifest
SHA-256. Two consumers can load different versions of a library and
its own dependencies in one session; catalog switches do not change
their pins. Retained manifests prevent dependency retirement.
See the [M52 guide](exact-package-dependencies-m52.md) and
[test evidence](../../evidence/m52-package-deps/verification.txt).

## M53: Installed package inspection

The serial controller can list installed versions, describe exact
dependency pins, and show which active or retained packages block
removal. Inspection does not run code, publish drafts or change the
disk format. See the [M53 guide](package-inspection-m53.md) and
[test evidence](../../evidence/m53-package-inspection/verification.txt).

## M54: Native executable ABI

A freestanding ring-3 test executable now boots without the Linux
personality or glibc and uses native memory, console, scoped storage,
nonlocal recovery and exit. The Luau VM and source compiler have not
been moved to this new ABI. See the
[M54 guide](native-executable-abi-m54.md) and
[test evidence](../../evidence/m54-native-abi/verification.txt).

## M54.1: Native ABI audit

ELF validation now finishes before mapping, rejects ambiguous page
layouts and requires a file-backed entry. Native mapping work is
bounded per call and input. The nonlocal jump restores floating-point
control settings, and native I/O rejects invalid sizes and null
arguments at its API boundary. Sanitized host checks, both QEMU NVMe
sector sizes and same-host rebuild comparisons passed.
See [audit evidence](../../evidence/m54-review/verification.txt).

## M54.2: Native ABI performance and safety

The loader initializes only pages it maps, and anonymous mappings
zero bounded spans before exposing pages. Tests cover exact byte
counts, reloaded page slack, and both sides of the arena boundary.
The paired QEMU run measured lower launch and mapping times on both
sector sizes. See [M54.2](native-abi-performance-m54.2.md) and
[verification](../../evidence/m54-speed/verification.txt).

## M55: Native Luau VM

Luau 0.748 executes trusted host-compiled fixtures directly in ring 3,
without glibc or a Linux personality. The native profile verifies
math and table operations, protected errors, time and memory limits,
and a scoped result surviving cold boot. The source compiler and full
package shell still use the existing compatibility profile.
See the [M55 guide](native-luau-vm-m55.md) and
[verification](../../evidence/m55-native-luau/verification.txt).

## M56: Native Luau source compiler

The native ring-3 profile now compiles submitted and scoped stored
Luau source and interprets the result, without JIT or the Linux
personality. Compiler exceptions and VM faults keep drafts from
being published. The full package shell is not yet native.
See [M56](native-luau-source-m56.md) and its
[test evidence](../../evidence/m56-native-source/verification.txt).

## M56.1: Compiler differential fuzzing

A bounded native-versus-host source corpus found a binary-prefix
number-conversion mismatch in the native C23 bridge. The fix is
covered by sanitized numeric parity checks and repeatable QEMU
source tests. See [M56.1](native-luau-compiler-fuzz-m56.1.md)
and [test evidence](../../evidence/m56-compiler-fuzz/verification.txt).

## M56.2: Compiler stress campaign

The expanded [source campaign](native-luau-compiler-stress-m56.2.md)
adds generated grammar combinations, stored inputs through 64 KiB, and
compiler limit checks against pinned host Luau across both Q35 NVMe profiles.

## M57: Stateful native Luau shell

The [native shell](native-luau-repl-m57.md) keeps globals and closures
between inputs, accepts multiline source, and exposes the scoped filesystem
operations through the resident controller. The controller still owns
publication.

## M58: Native packages and checked activation

The [native Luau package shell](native-luau-packages-m58.md) now loads
published packages and runs checked installs and activations against the
proposed catalog. Existing dependency pins, object identity, and explicit
controller publication are unchanged.

## M59: Package disk handoff and resumable regression testing

The [package gate](native-package-gate-m59.md) verifies one disk across
native and compatibility cold boots and resumes from completed test stages
without crediting interrupted tests. No disk format or runtime change.

## M60: Shared Luau package loader

Native and compatibility guests use [one package loader](shared-luau-package-loader-m60.md)
for verified imports, cache isolation and failure cleanup. Disk format and
controller authority remain unchanged.

## M61: Durable remounts and Luau binding consistency

[M61](recovery-and-repl-m61.md) requires a successful durability
fence before exposing a recovered filesystem, stops using an NVMe
controller after an uncertain completion, and aligns hosted and
compatibility REPL bindings with the native profile. The linked
evidence separates host fault injection from QEMU integration tests
and records the unfinished review items.

## M62: Broker budgets and failure containment

[M62](broker-budgets-m62.md) carries CPU time across ring-3 entries
and keeps per-input trap and output budgets separate for each client.
The multi-client supervisor can keep the peer available after a client
stops. Native Luau does not yet run through this broker.

## M63: Durable broker receipt recovery

[M63](broker-recovery-m63.md) suspends the broker after an uncertain
publication and requires a fenced mount before consulting its receipts.
QEMU tests cover both an unpublished mutation and a durable mutation
whose acknowledgement was lost, including cold retry without duplicate
writes.

## M64: Empty Luau package helpers

[M64](empty-luau-helpers-m64.md) makes verified zero-length helpers
load consistently in the native and compatibility profiles. Package
entries still require nonempty source.

## M65: Verified Luau package reads

[M65](verified-package-reads-m65.md) verifies a source payload once
per sequential import, then serves its 4 KiB slices from a bounded
resident snapshot. It preserves manifest checks and the separate
executed-module cache.

## M66: Profile-aware package checks

[M66](profile-aware-package-health-m66.md) labels each health result
with the runtime and lets the controller refuse a check intended for a
different runtime before opening a draft. The package disk remains
interoperable; a health pass is not portable between profiles.

## M67: Native build reproduction

[M67](native-build-reproduction-m67.md) records build inputs and
checks fresh-build ELF/EFI hashes. Different clean checkout paths and
job counts matched on one host. Independent-host reproducibility
is still unproven.

## M68: Explicit Luau package filesystem access

[M68](explicit-luau-package-access-m68.md) removes filesystem
access from imported modules' default environment. Shell callers can
still pass a narrowly chosen operation or data explicitly. The revised
native and compatibility runtime labels end in `-v2`.

## M69: EidolonFS chunking study

[M69](efs-chunking-study-m69.md) measures seven candidate chunking
policies across seven edit workloads. Content-defined boundaries reused
more after offset shifts; smaller fixed blocks worked better for aligned
and sparse writes. The current on-disk format is unchanged.

## M70: Immutable file manifests

[M70](file-manifest-pool-m70.md) is a host-only prototype that
stores immutable file versions as ordered content IDs. Versions share
chunks and restore independently. The native EidolonFS disk format
remains unchanged.

## M71: File-manifest stress campaign

[M71](file-manifest-stress-m71.md) compares generated file versions
against an independent manifest oracle, exercises interruption and
reopening, and rejects short destination writes instead of reporting
an incomplete restore as successful.

## M72: NVMe controller reset and recovery

[M72](nvme-reset-m72.md) resets and rediscovers the quarantined Q35
controller before fenced broker remount. It proves both sides of an
uncertain append without automatic replay and leaves the controller
offline if disable cannot be confirmed. Tested in QEMU only.

## M73: NVMe recovery hardening

[M73](nvme-reset-hardening-m73.md) checks the controller's PCI
configuration before reset and fences broker storage until the remount,
namespace check and service reprobe succeed. The twelve-case Q35 matrix
adds post-reset admission failures, PCI identity and volume geometry checks.

## M74: Bounded frame ownership

[M74](frame-pool-m74.md) introduces an eight-frame resident pool
with per-owner leases, explicit CPU mapping lifetime, a modeled DMA
quarantine path and zeroed reuse. Two actual ring-3 tasks exercise
ordinary memory accesses and recovery from pool exhaustion in QEMU.
The production Luau and NVMe allocations are unchanged.

## M75: Backed frame reservations

[M75](frame-budgets-m75.md) adds hard frame limits, backed
reservations and all-or-nothing allocation to the bounded frame pool.
Dirty and DMA-quarantined pages remain charged until scrubbed. This is
a flat, fixed-table prototype; production Luau and NVMe are unchanged.

## M76: Delegated frame reservations

[M76](frame-delegation-m76.md) subdivides existing backed
reservations across a fixed budget tree, applies ancestor limits
without double-counting pages, and retains a retiring child's
delegation until its final charged frame is scrubbed.

## M77: Read-only frame loans

[M77](frame-loans-m77.md) lets a ring-3 task read a lender-owned page
without copying it while writing to a separate page charged to the borrower.
A loan keeps the input pinned and blocks writable CPU and modeled DMA
grants until the resident revokes it. Both Q35 sector sizes passed.
The frame-pool profile is still separate from production Luau and NVMe.

## M78: Native Luau memory baseline

[M78](luau-memory-m78.md) measures native compiler and VM allocation
peaks separately on the existing allocator. A 63,029-byte stored program
peaked at 2.89 MiB in the compiler arena; a separate retained-table workload
used 3.31 MiB of the VM's 4 MiB arena. The compiler and VM return to their
respective baselines after compilation and VM reset. Static seed backing
is reported separately. The ordinary native source profile has no diagnostics.

## M79: On-demand Luau backing

[M79](luau-demand-backing-m79.md) removes the 40 MiB static anonymous
backing from an opt-in profile and supplies zeroed conventional pages from
a bounded seed pool. The native allocator and its limits are unchanged.
It used 448 KiB of backing at shell startup, returned compiler tail pages
after evaluation, trimmed VM pages on reset, and returned every remaining
page on worker exit. This is not a system-wide physical allocator.

## M80: Discontiguous physical backing

[M80](luau-backing-spans-m80.md) lets the optional native Luau pool
combine usable UEFI memory ranges without requiring one contiguous
20 MiB run. The host checks an unsorted, fragmented map; the Q35 spread
profile backed the normal workload from four separated physical spans,
preserved the virtual layout and allocator accounting, and returned
all pages. The ordinary native profile is unchanged.

## M81: Seed frame allocator

[M81](seed-allocator-m81.md) gives the seed-owned frame allocator
hybrid run/frame descriptors, a fragmented firmware backing path, and
protected recovery data and descriptor capacity. The prior M74–M77
tests run against the same allocator as the 5,120-frame test. Luau,
the broker, and NVMe are not yet consumers of this allocator.

## M82: Native Luau uses seed-owned frames

[M82](luau-seed-ownership-m82.md) replaces the default native Luau
anonymous arena arrays with on-demand leases from the seed allocator.
A worker gets a new identity and a 20 MiB limit and backed reservation.
Allocations are revoked and scrubbed on exit; OOM allows continued
input but prevents publication. Broker and NVMe ownership are still separate.

## M83: Write-protected media acceptance

[M83](efs-write-protection-m83.md) verifies the no-flush mount
contract with a real read-only host descriptor and an independent
writable-cache model whose flush fails. This is an item 5 verification
slice. It does not change NVMe, broker, or Luau memory ownership.

## M84: Release verification matrix

[M84](release-gate-m84.md) adds a fail-closed test entry point for
the actual source archive. The machine-readable register distinguishes
mapped test results from coverage gaps. Passing mapped checks does not
certify the full design register.

## M85: Exact-lease frame reclaim

[M85](exact-frame-reclaim-m85.md) makes native Luau reclaim the
exact retired leases it held. A host and Q35 fixture show that a
different owner's earlier dirty frame remains charged and untouched.
NVMe and broker-client backing are not migrated in this milestone.

## M86: Atomic batch frame reclaim

[M86](batch-frame-reclaim-m86.md) preflights an owner's entire
retired lease list before scrubbing any page. A modeled pending
DMA grant prevents the whole batch from returning. This is a shared
allocator primitive, not an NVMe or broker-client migration.

## M87: Seed-backed storage and broker clients

[M87](seed-backed-storage-m87.md) implements item 3 for the
supported Q35 profiles. The NVMe controller and the multi-client
broker use seed-owned frame leases. Uncertain controller access keeps
the DMA frames quarantined; verified disable precedes their scrub and
return. Broker task retirement returns its private pages independently
of peers. Older compatibility/test images remain separate; native Luau
storage routing to the restartable broker is item 4, not included here.

## M88: Storage lease review fixes

[M88](storage-lease-review-m88.md) releases rejected, fenced and
retired service task pages without immediately reacquiring them, and
requires backing and existing commitments to fit before renewing a root
reservation. The NVMe lease protocol is unchanged. Item 4 remains open.

## M89: Resident broker endpoint

[M89](broker-endpoint-m89.md) separates the broker's resident request
interface from its standalone console. The existing clients use that
interface for receipt recovery and service replacement. The native Luau
transport and its end-to-end acceptance case are not yet connected.

## What remains

Keep the compatibility build as a regression target and verify
cross-host builds before claiming reproducibility. Storage policy
measurement, document live evaluation and native code generation
remain separate.
