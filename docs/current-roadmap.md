# Next steps, in dependency order

[Project status](../PROJECT-STATUS.md) · [Verification](current-verification.md)

| Original item | Evidence (through M107) | Remaining boundary |
| --- | --- | --- |
| 1. Make the frame model real | M81 replaced the eight-frame-only core with the seed pool; fragmented scale, bounded ordinary refusal and recovery capacity tested. | Fixed bounded pool; machine-wide scaling/performance and SMP not established. |
| 2. Put native Luau on it | M82 default on-demand arenas; existing workload parity, release on exit and non-publishing OOM demonstrated. | [Fixed worker backing](native-worker-frame-ownership.md) (image, stack, mailbox, private page tables), decoder scratch and broker slot code are now leased per incarnation. Upper resident paging, trap stacks and supervisor metadata stay kernel-owned; single vCPU only. |
| 3. Move NVMe and broker memory | M87–M88 lease-backed NVMe, broker clients and service slots, 12-case Q35 controller matrix and quarantine/teardown checks. M90/M91 combine Luau, NVMe and service-slot backing. | No legacy-wide migration, IOMMU, or physical controller qualification. |
| 4. Route native storage through restartable broker | M90 journal; M91 ordinary filesystem draft+controller path verifies session survival, receipt lookup, conflict refusal and one application on Q35. M92 adds package/REPL parity; M93 proves rolling retention and cold refusal of retired IDs. M94 makes brokered Luau the default and proves cold return from the fallback. | Controller package maintenance is fenced but not covered by ordinary draft receipts. EidolonFS remains resident deliberately. |
| 5. Make the project verifiable | Host read-only-device test, exact-archive release gate, same-host independent builds and Q35 write-protected EFI/NVMe verification (M95), and bundled GCC 14 runtime archives (M96). | Second-host reproduction passed for the native ELF and EFI on two Debian hosts; [receipt](../evidence/native-build-cross-host.md). |

## Storage lineage

[M103](history/eidolonfs-lineage-m103.md) implements the [storage lineage plan](f3-lineage-plan.md).
Receipts and drafts identify their originating history; returning broker
clients must bind their scope before appending or querying.

## Directory capabilities

[M104](history/native-directory-drafts-m104.md) adds directory-scoped Luau drafts
that stage file creation, replacement and rename. The resident publishes
all edits with their receipt in a single root update.

## Working copies

[M105](history/native-workspaces-m105.md) adds a boot-local scoped working copy with
an immutable launch view, private edits and explicit controller publication.
A [saved checkpoint](native-working-copy-checkpoints.md) can retain one sealed
batch across reboot without publishing it. Independently writable durable
working copies and pre-action restore points remain separate work. The
[home-sandbox design](sandbox-homes.md) sets the direction for durable
sandboxes: latent and active sandboxes, phantoms, and commits up and down.

## Native executables stored on disk

[Static ELF inspection](native-static-elf-inspection.md) reuses the native
loader's bounded layout checks on one committed EidolonFS file under
`/work/`. [M107](native-launch-contract.md) settles the start-up contract and
loads that file: only the controller launches, with a pinned-and-rechecked
file, bounded arguments, a time and memory budget, and capability handles
instead of namespace authority. The default grant is console output. Each
launch uses private leased frames and an immutable executable view, not a
writable filesystem working copy. A map past the virtual memory budget
fails without ending the program. [Memory M2](native-memory-plan.md#m2-as-built)
backs anonymous reservations at first touch; unavailable backing ends
only that sandbox as out of memory. Time budgets also bound input waits.
Exit, fault, timeout and out-of-memory restore the frame baseline and
leave a boot-local receipt. File grants read the live
object by identity; pinning them like the executable is follow-up work for
concurrent launches or delegated grants.

One program starting another, threads, and multi-core execution with
core pools arrived in #44 ([processes, threads and core pools](native-processes-and-core-pools.md)).
Stored programs can also hold a [read-only directory
grant](native-launch-contract.md#read-only-directory-grants): list beneath it,
and open files that are pinned at open. A [write
grant](native-launch-contract.md#write-grants-a-proposal-not-a-publication)
lets a foreground program propose one edit that the controller commits or
discards. Still separate: several edits per launch, writable-directory and
shared-mapping grants, drafts from background jobs, durable receipts, and a
native C library. Self-hosting goes through
[Lub](lub-design.md), which is active alongside Eidolon: Eidolon's
features are still built first, in C, and migrated afterwards. Lub itself is developed in its own
[repository](https://github.com/Earnest-Williams/lub).

## Discovery

The [discovery design](discovery-design.md) is the approved architectural
baseline for finding things by association: a public Lub library,
provisionally `find`, with `esk` as its interpreter, over the knowledge
Eidolon already holds. Its eight invariants bind later work; notably,
discovery never authorizes, never changes what ordinary resolution
selects, and is never an independent source of truth. None of it is
implemented. Work starts with its foundations, which are useful on their
own: stable execution identities, lifecycle and publication records, and
observation policies (§23.1), then ordered enumeration, retained domain
views, version-aware references and dependent retention in EidolonFS
(§23.2, §23.4). The language features it needs are tracked in
[Lub's roadmap](https://github.com/Earnest-Williams/lub/blob/main/docs/roadmap.md).
Agents use the same facility as their memory.

## Live connections, panes and desktops

The [live connections plan](live-connections-plan.md) is the long-term design
for connecting running programs and for every view of them, desktops
included. None of it is implemented. The first connection follows the
[workbench plan](workbench.md#proposed-sequence); the rest is not
scheduled. Its steps and what each depends on are in the
[future systems plan, section 15](future-systems-plan.md#15-live-connections-panes-and-desktops-l).
Until then, new interfaces should not rule it out: name inputs and outputs
by handle, keep a job's lifetime separate from whatever displays it, and
give every facility a path that needs no agent.

## Recommended next acceptance gates

1. **Build evidence gate met on the reference Debian toolchain.** A GitHub
   Actions run and a separately set-up host reproduced the same native
   ELF and EFI bytes from one exact revision. This does not establish
   reproduction on other compilers or operating systems. See the
   [build receipt](../evidence/native-build-cross-host.md).
2. **Only then expand storage and execution authority.** Define shared
   mappings, writable working copy behavior, checkpoints and pin lifetime.
   Measure native content-addressed layout before freezing CDC parameters
   or enabling general object import. Moving the FS service out of the
   kernel is later work. Shared mappings and DMA still need explicit
   revocation and ownership designs. Namespaces follow the agreed
   [namespace design](eidolonfs-namespace-design.md). The native entropy
   source that random-ID volumes need arrived in
   [M98](history/native-time-entropy-m98.md). Capability-based broker file
   operations now include [single-file grants](native-file-capabilities.md)
   and [directory drafts](history/native-directory-drafts-m104.md). Delegation and
   durable grants are separate work.
3. **Keep discovery claims bounded as coverage widens.** Add untuned
   emulated targets and validate independent real I/O on supported
   peripherals. Do not call inventory a working driver. Emulator
   throughput is not a basis for real-device codec policy.

Systems not yet on this roadmap (self-hosting, kernel update without a
reboot, the detachable boot seed, broader sandbox and document settings, an
agent interface beyond its first pieces (the [host model link](host-model-capability.md),
resident launches and [durable conversations](conversation.md)), general USB keyboard support, multiprocessor and IOMMU, networking, a
graphics service, per-object encryption and backup) are
planned, in dependency order, in the [future systems plan](future-systems-plan.md).
Its first small items have landed: kernel clocks in
[M98](history/native-time-entropy-m98.md), on-disk timestamps in
[M99](history/eidolonfs-timestamps-m99.md), and receipt times, the
[lifecycle vocabulary](lifecycle-states.md), the kernel log, a PS/2 keyboard
and a framebuffer text console in [M100](history/time-logs-console-m100.md), and
interrupt-driven input, key events for Luau, system settings, log-first
output and crash dumps in [M101](history/interrupts-settings-crash-m101.md), and NVMe
MSI-X, the HPET and driver-proof crash dumps in
[M102](history/nvme-irq-hpet-crash-m102.md). On the tested Q35 profiles the HPET
cross-checks the TSC; the local APIC timer wakes timed sleeps. The tested
Q35 configuration also supports [one directly attached USB boot keyboard](x64-usb-boot-keyboard.md)
without an 8042, and [named sandbox settings](native-sandbox-settings.md)
can select the worker's keyboard layout without changing its authority.

The purpose and proposed interfaces in the historical notes explain where
these systems may go. An interface described in a plan is not a shipped feature.
