# Current runtime: Luau, frame ownership and the broker

[Project status](../PROJECT-STATUS.md) · [Architecture](current-architecture.md) ·
[Storage](current-storage.md)

## Select the right image

| Build | What runs | Storage contract |
| --- | --- | --- |
| `guest-native-source` | Default native Luau source compiler and interpreter. | Scoped filesystem calls and package reads go through the restartable broker; only the controller publishes. |
| `guest-native-direct` | Explicit fallback to the former native source profile. | Direct resident service and no broker receipt recovery. Do not use to retry uncertain writes. |
| `guest-native-journal` | M90 opt-in native Luau client of the restartable broker. | Explicit `journal` under `/work/a`, with append IDs and receipts. Direct Luau draft mutations are refused. |
| `guest-native-broker-fs` | Compatibility target name for the same M94 brokered build. | Seal in Luau, publish at the controller, query a durable commit receipt. No M90 `journal` in this image. |
| `guest-native-smp-probe` | Opt-in Q35 native image with stored-program execution on application processors (APs), background launches, and core pools. The default image does not enable AP execution. | The boot processor retains ownership of storage and publication. Launches read through bounded file pins. |
| `guest-broker-multi` | Separate two-client broker validation image. | Per-client namespaces, epoch-scoped handles, stable receipt keys, and isolated teardown. Not a Luau image. |
| `guest-luau` | Earlier Linux-ABI experiment with a userspace compatibility personality. | Test fixture, not a general Linux distribution or the native runtime. |

There is also a host-side `eid` embedding and a host-compiled native-VM
fixture. These test components are not substitutes for compiling source
inside the native guest. See [source execution](history/native-luau-source-m56.md),
[REPL](history/native-luau-repl-m57.md), [native ABI](history/native-executable-abi-m54.md), and
[ring-3 compatibility personality](history/ring3-luau-personality-m50.md).

## REPL and authority

At the controller prompt, `eid` starts the native guest. `luau>` accepts
statements, expressions and multiline input; `:run path` compiles stored
source, `:edit path` opens the [Luau line editor](workbench.md#editing-files-in-the-guest-w4),
`:cancel` abandons incomplete input, and `:quit` returns control.
`fs.begin(); fs.write("notes","example"); fs.seal()` prepares a draft.
`:run` reads the shell's own draft first. `:commit` asks the controller to
publish a sealed draft: the worker pauses, the console asks `publish? [y/N]`
on its own prompt, and the same shell continues with a fresh session. It is
refused under a `run` launch, during a health check, and in a capability
session. An answered prompt renews the shell's per-input budgets, as a line
of input does; a refusal renews nothing. For an operation ID, exit to the
controller and run `commit 73` (choose a fresh ID). After a lost reply use
`receipt 73`. `fs.commit` is intentionally
unavailable. For options and limits see [M91](history/native-broker-fs-m91.md).

The native runtime maps a bounded included ELF, checks segment ranges and
permissions, uses a guarded stack, and exposes a small native trap ABI.
Luau starts without unrestricted host OS access. Its `os` library has only
the clock functions (`time`, `date`, `clock`, `difftime`) over the kernel
clocks, in UTC, and is absent in package health checks; see
[M98](history/native-time-entropy-m98.md). The resident side grants
scope and validates paths rather than trusting the language environment.
The REPL renews input budgets and is backed by hardware timer enforcement;
an uncaught failure makes the session non-publishable. Native means executing
in Eidolon's userspace, not that Luau JIT-compiles source.

Package loading uses the [shared lookup rules](history/shared-luau-package-loader-m60.md),
[local module rules](history/package-local-modules-m51.md), and the
[profile-aware health gate](history/profile-aware-package-health-m66.md).
In M92, Luau package resolution and verified source reads go through the broker, including the read-only health worker. Package ingress staged by Luau uses ordinary brokered `fs`. The controller still owns checked install, activation and other maintenance; their mutations are not covered by the native draft receipt ledger. See [M92](history/native-broker-parity-m92.md).

## Processes, threads and core pools

The [opt-in Q35 SMP image](native-processes-and-core-pools.md) lets native
stored programs run ring-3 slices on APs, including concurrent threads in
one sandbox. An AP can answer a granted clock read or a short,
read-only virtual-memory query locally within its slice. Calls that
change authority, mappings or storage still return to the boot processor,
which serves the console, allocator, storage broker and filesystem.
In this image, `run` and `start` both return to the console, and `jobs` lists
the live launches. For an interactive launch use
`run --grant input`. Send a line with `input JOB TEXT` or a key event with
`key JOB CODE [ASCII]`. Normal console keystrokes stay with the controller;
`start` does not grant input. When there is no work for the boot
processor, it sleeps until AP completion, routed input, or a scheduler
timer wake.

The prototype's limits are shown below. The storage pool has separate
[lease bounds](current-storage.md#eidolonfs-and-its-limits).

<!-- BEGIN GENERATED LIMITS: runtime -->

| Limit | Value |
| --- | --- |
| Child entries per launch tree | 8 |
| Child entries machine-wide | 16 |
| Background roots | 8 |
| Extra threads per sandbox | 6 |
| Logical processor slots, including the boot processor | 16 |
| Reserved recovery frames | 16 |
| Embedded Luau VM arena | 4 MiB |
| Embedded Luau compiler arena | 16 MiB |
| Unacknowledged AP slice timeout | 250 ms |

<!-- END GENERATED LIMITS: runtime -->

The separate working copy snapshot
and pinned launches can coexist; both retain their own storage views.
The controller's Luau runtime draws frames from the same native pool
without holding capacity for future maps. Its frames are given back
when the session exits, even if it leaves a sealed working copy; the
storage snapshot remains.
Dedicated and shared pools reserve the boot physical core. One logical
processor per eligible physical core runs work; its SMT siblings are
not separately offerable. Each AP's local timer is calibrated against the
boot reference clock before work is
dispatched; quota accounting uses common time units instead of assuming
QEMU's timer rate. Unsupported or unstable timers are refused. This is
verified on Q35, not on physical hardware. Losing a core can reduce pool
capacity below what was available when its quotas were admitted.

An AP that has not returned its slice within the timeout above is permanently excluded
from dispatch for the current boot. The affected sandbox is ended and the
console keeps running. The kernel cannot assume an unacknowledged AP
flushed its old mappings, so it retains the affected sandbox backing and
any ancestor budget records needed to own it until reboot rather than
scrubbing or reusing them. An ordinary acknowledged return restores the
resident address space before the boot processor can reuse the backing.

## Memory contracts

The frame model keeps separate owner, budget, access and lifecycle state.
Physical spans come from the validated firmware handoff. Contiguous runs
can split per frame without reissuing the lease identity. Batch admission
checks capacity and ancestors' limits/reservations before mutating ownership.
Normal allocation may not consume the reserved recovery frames.
[Stored launches](native-memory-plan.md#m2-as-built) reserve virtual
data pages, including zero-filled ELF tails, without holding physical
frames. The boot core allocates zeroed backing at the first permitted
touch; exhaustion ends the sandbox, not the console.

The default native compiler and VM arenas are demand backed. Native worker executable and data pages, user stack,
mailbox and the private CR3 hierarchy are leased to a fresh child account
at admission. In the single-vCPU profiles, restoring host CR3 and clearing
guest mappings precedes scrubbing and returning a lease. Teardown drops the
drained child, not merely its physical pages. The [fixed backing
note](native-worker-frame-ownership.md) describes the scope and evidence.

Native broker task leases and NVMe pages share the seed pool with Luau in
the combined images. Each live broker slot owns six stack/mailbox frames,
its RX copy (up to four frames, currently one) and its high-window leaf
page table. The two slots have separate budgets so a candidate can run
its probe without retiring the current broker. Rejecting a probe returns
only the candidate's frames; accepting it returns the old slot's frames.
A return follows restoration of the host CR3, removal of the slot's leaf
and mappings, and a scrub. The slot's frames have no DMA grants. Immutable
linked-in image bytes, the common broker CR3 and upper tables, CPU context,
trap stacks and filesystem staging remain supervisor-owned. Native codec
jobs lease their scratch and a leaf table through a separate child
reservation, within the resident paging hierarchy. This is a
single-vCPU mapping boundary for those helpers, not an alias-wide W^X or
general multicore revocation claim.

See [seed allocator](history/seed-allocator-m81.md),
[native arena cutover](history/luau-seed-ownership-m82.md),
[batch reclaim](history/batch-frame-reclaim-m86.md) and
[reclamation review](history/storage-lease-review-m88.md).

## Restart and receipts

The M90 journal pairs each append and its receipt in one generation. The
receipt survives replacement and reboot; the file handle is valid only
for the broker epoch. In M91, the draft lives in the resident service
(`src/efs_service.c`), so it can survive the ring-3 broker dying after
forwarding. The kernel holds the exact in-flight result. A volume remount
is a larger failure and may throw away a volatile draft.

M91 controller `commit` attaches a record to the draft before publishing:
ID, published generation and a digest of the ordered mutation requests.
Same-ID retries return the recorded outcome without publishing twice.
Changed mutation bytes under an existing ID are refused. Receipt lookup
fails closed while the volume cannot be fenced. The latest 64 receipts are retained; a new commit rotates out the oldest atomically. Controller IDs are positive and capped at 9,007,199,254,740,991; fresh IDs must increase. A pruned or skipped ID below the latest committed ID returns RETIRED, never a fresh operation. This is not evidence that the ID was applied. See [M93](history/native-receipt-retention-m93.md). This is not yet a scalable operation stream
or a general durable transaction-outcome API.

See [M89 resident attach](history/broker-endpoint-m89.md),
[M90 journal](history/native-journal-m90.md), [M91 ordinary drafts](history/native-broker-fs-m91.md),
and [fenced standalone recovery](history/broker-recovery-m63.md).
