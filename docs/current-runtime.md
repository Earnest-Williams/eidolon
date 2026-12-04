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
| `guest-broker-multi` | Separate two-client broker validation image. | Per-client namespaces, epoch-scoped handles, stable receipt keys, and isolated teardown. Not a Luau image. |
| `guest-luau` | Earlier Linux-ABI experiment with a userspace compatibility personality. | Test fixture, not a general Linux distribution or the native runtime. |

There is also a host-side `eid` embedding and a host-compiled native-VM
fixture. These test components are not substitutes for compiling source
inside the native guest. See [source execution](native-luau-source-m56.md),
[REPL](native-luau-repl-m57.md), [native ABI](native-executable-abi-m54.md), and
[ring-3 compatibility personality](ring3-luau-personality-m50.md).

## REPL and authority

At the controller prompt, `eid` starts the native guest. `luau>` accepts
statements, expressions and multiline input; `:run path` compiles stored
source, `:cancel` abandons incomplete input, and `:quit` returns control.
`fs.begin(); fs.write("notes","example"); fs.seal()` prepares a draft.
`:run` reads the shell's own draft first. `:commit` asks the controller to
publish a sealed draft: the worker pauses, the console asks `publish? [y/N]`
on its own prompt, and the same shell continues with a fresh session. It is
refused under a `run` launch, during a health check, and in a capability
session. For an operation ID, exit to the controller and run `commit 73`
(choose a fresh ID). After a lost reply use `receipt 73`. `fs.commit` is intentionally
unavailable. For options and limits see [M91](native-broker-fs-m91.md).

The native runtime maps a bounded included ELF, checks segment ranges and
permissions, uses a guarded stack, and exposes a small native trap ABI.
Luau starts without unrestricted host OS access. Its `os` library has only
the clock functions (`time`, `date`, `clock`, `difftime`) over the kernel
clocks, in UTC, and is absent in package health checks; see
[M98](native-time-entropy-m98.md). The resident side grants
scope and validates paths rather than trusting the language environment.
The REPL renews input budgets and is backed by hardware timer enforcement;
an uncaught failure makes the session non-publishable. Native means executing
in Eidolon's userspace, not that Luau JIT-compiles source.

Package loading uses the [shared lookup rules](shared-luau-package-loader-m60.md),
[local module rules](package-local-modules-m51.md), and the
[profile-aware health gate](profile-aware-package-health-m66.md).
In M92, Luau package resolution and verified source reads go through the broker, including the read-only health worker. Package ingress staged by Luau uses ordinary brokered `fs`. The controller still owns checked install, activation and other maintenance; their mutations are not covered by the native draft receipt ledger. See [M92](native-broker-parity-m92.md).

## Memory contracts

The frame model keeps separate owner, budget, access and lifecycle state.
Physical spans come from the validated firmware handoff. Contiguous runs
can split per frame without reissuing the lease identity. Batch admission
checks capacity and ancestors' limits/reservations before mutating ownership.
Normal allocation may not consume the 16 recovery frames.

The default native arenas are demand backed: 16 MiB for compiler memory
and 4 MiB for the VM. Native worker executable and data pages, user stack,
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
single-vCPU mapping boundary, not alias-wide W^X or a multicore revocation
claim.

See [seed allocator](seed-allocator-m81.md),
[native arena cutover](luau-seed-ownership-m82.md),
[batch reclaim](batch-frame-reclaim-m86.md) and
[reclamation review](storage-lease-review-m88.md).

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
fails closed while the volume cannot be fenced. The latest 64 receipts are retained; a new commit rotates out the oldest atomically. Controller IDs are positive and capped at 9,007,199,254,740,991; fresh IDs must increase. A pruned or skipped ID below the latest committed ID returns RETIRED, never a fresh operation. This is not evidence that the ID was applied. See [M93](native-receipt-retention-m93.md). This is not yet a scalable operation stream
or a general durable transaction-outcome API.

See [M89 resident attach](broker-endpoint-m89.md),
[M90 journal](native-journal-m90.md), [M91 ordinary drafts](native-broker-fs-m91.md),
and [fenced standalone recovery](broker-recovery-m63.md).
