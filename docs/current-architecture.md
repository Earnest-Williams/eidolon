# Current architecture: from firmware to a durable change

[Project status](../PROJECT-STATUS.md) · [Runtime](current-runtime.md) ·
[Storage](current-storage.md) · [Hardware](current-hardware.md)

## Boot paths are different products

1. **Bring-up seed:** UEFI loads PE/COFF, the seed reads the firmware memory
   map and exits boot services with the matching key, then hands control to
   the kernel. The default image prints through COM1 and can inventory
   CPU and PCI hardware, identify supported reference cells, and emit a
   structured plan. Bare `make` does not produce a fully integrated Luau VM.
2. **Native-storage images:** a profile connects native NVMe to a known
   EidolonFS volume and launches a resident controller. Its EFI image includes
   the selected worker image. The worker's user mappings and identity are
   established after boot rather than inherited from firmware.
3. **Trial/selector images:** a separate boot selector works with generations
   and health/confirmation records. M36 pairs an exact OS image with an
   archived FS revision and selects the predecessor pair after a failed
   trial. M37 reuses explicitly retired orphan pins. These tests do not
   mean every runtime profile is a boot-selector image.

The default native Luau path since M94:

```text
OVMF -> seed -> kernel / frame owner tree / NVMe
                      |
                      +-- resident EidolonFS and controller
                      |     +-- scoped draft + durable receipt at commit
                      |
                      +-- ring-3 Luau -- bounded mailbox -- supervisor
                      +-- ring-3 broker -- separate mappings -- supervisor
```

The kernel is still the trusted implementation of storage and the hardware
drivers. The REPL, source compiler, worker and broker are not equivalent
authorities. The broker forwards a checked operation. It cannot independently
publish an ordinary draft. The controller decides whether to publish, and
EidolonFS decides which generation became visible.

## Ownership and authority are separate

- An owner pays for frames, is bounded by a limit, and may hold a backed
  reservation. Mentally separate that from who can access the bytes,
  whether DMA is outstanding, and whether a released page can be reused
  yet. Exit does not by itself revoke device access.
- A writable draft is not a writable live namespace. Sealing does not
  commit. A successful broker reply in ring 3 cannot substitute for the
  controller's durable receipt. A stale volatile handle cannot be
  resurrected from a durable outcome.
- A content ID identifies decoded content, not a device, virtual address,
  file size, or physical allocation. A boot trial's filesystem pin selects a
  recoverable revision; package objects remain identified by content.
- Existing mappings, grants, and retained generations have lifetimes that
  must be observed independently before their backing can be reused.

## Failure boundaries

| Event | What survives or changes |
| --- | --- |
| Luau compile/runtime failure or budget exhaustion | Error handling leaves the usable prompt where the profile permits it; failed sessions cannot publish. Revocation returns owned arena frames. |
| Broker exits after forwarding an ordinary draft operation | In M91 the resident draft and result survive the broker, and an already executed operation is not reissued. |
| Broker reply is lost after publication | Controller looks up the durable receipt by original ID. Reusing that ID with different contents is refused. |
| NVMe command ownership or publication is uncertain | Do not reuse affected frames early or interpret missing acknowledgments as failure to commit. Resolve controller ownership and fence/remount before answering receipts. |
| Controller remount or VM cold boot | Volatile drafts and handles may be lost. Durable generations and receipts can be reopened after validation. |
| Trial image fails health/watchdog | The tested selector path returns to the nominated earlier OS/filesystem pair, not arbitrary repair of corrupted media. |

## Source map

| Path | Purpose |
| --- | --- |
| [src](../src) | Firmware handoff, kernel, PCI/CPU, block and NVMe, EidolonFS, trial/boot/small durable stores. |
| [guest](../guest) | x86 trap and mapping code, Luau port, frame model, brokers, object decoder workers and test fixtures. |
| [shell](../shell) | Host Luau shell, common FS dispatch, package lookup and verification, package object metadata. |
| [ports](../ports), [portable](../portable), [knowledge](../knowledge), [lab](../lab) | Board experiments, portable bytecode, hardware/recipe metadata and learning fixtures. They are not a hidden general driver service. |
| [tools](../tools), [tests](../tests), [evidence](../evidence) | Image construction/inspection, build and QEMU runners, host tests, archived evidence. |
| [vendor](../vendor) | Pinned third-party Luau and musl inputs and C++ archive hashes. Their licences are not an Eidolon licence. |

See [composition](composition.md), [candidate assembly](candidate-assembly-plan.md),
[boot trials](boot-trial.md), and the [watchdog](watchdog.md) for the original
interfaces. Historical designs may describe larger future contracts.
