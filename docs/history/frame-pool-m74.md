# M74: Bounded resident frame ownership and reclamation

This is the first memory-management slice of proposal revision 8. It
adds a resident allocator for eight 4 KiB frames and a dedicated Q35
profile that uses them as private writable data pages for two ring-3
tasks. The ordinary broker, Luau arenas and the NVMe driver's own DMA
buffers still use their original allocation paths.

## Ownership and lifetime

- Each allocation has a nonzero owner and a monotonically increasing
  lease serial. A reused index is not a new grant to the old owner.
- A writable user mapping is tracked separately from frame ownership.
  A mapped frame cannot be retired. The fixture installs a non-global,
  non-executable PTE only for the matching task, enters ring 3 and
  returns to the resident CR3, then removes the PTE before releasing
  the mapping record. This is one vCPU without PCID, not SMP shootdown.
- The DMA grant is a separate token. Retirement with an outstanding
  grant quarantines the frame without changing its owner. Only the
  matching completion transitions it to dirty/reclaimable. This
  milestone models the device side in the fixture; no real device
  receives one of these pages.
- Dirty pages are not allocatable. A bounded scrub zeroes every byte
  before making a page available. No frame is handed out on exhaustion,
  and the resident path can still report, retire and scrub: metadata,
  trap stacks and reporting do not allocate from this pool.

The ring-3 fixture fills pages with known data, exhausts the pool, stops
one task and demonstrates that the other retains its own data and can
reuse the stopped task's ordinary pages only after scrubbing. A modeled
DMA page stays unavailable until the right receipt and another scrub,
then the second task reads zero and writes to it normally. There is no
filesystem write during the check.

## Re-run

```sh
make OUT=build MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool
```

The sanitizer-enabled host test exercises 4,096 reuse cycles, lease
and completion checks, and scrub bounds. The QEMU fixture runs in the
normal boot path on both tested NVMe sector sizes. See
[release verification](../../evidence/m74-frame-pool/verification.txt).

Not implemented here: a general physical frame allocator, real DMA
grant integration, hierarchical budgeting, multiple mappings per frame,
shared pages, copy-on-write, or checkpoints. No hardware was tested.
