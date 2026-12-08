# M37: Reusable archive slots without invalidating boot rollback

M36 proved that the recovery kernel and its filesystem generation could
boot as an exact pair. Its four write-once archive slots meant an abandoned
upgrade could permanently consume a slot. M37 adds *explicit* retirement
of an exact archived identity on opt-in volumes, without an automatic
retention policy.

`mkefs.py --recycle-pins` reserves the same four slots, but sets incompatible
bits 0 and 1. M36 binaries refuse the new feature. Older EidolonFS volume
formats behave as before, including write-once `--pins` volumes. No in-place
conversion is provided.

## Retirement protocol

- The native maintenance profile runs only when booted as the stable
  confirmed pair, with no active clients. It reads **both** alternating
  boot journal sectors and checks sequence continuity, semantics, and every
  named binding (both confirmed and trial pairs). A missing sector is
  acceptable only when it is blank and the other is the initial record.
  Corrupt journals and unreadable or inconsistent bindings refuse
  retirement. A past candidate in a retained journal still counts.
- A trusted test configuration requests one exact volume UUID, generation
  and archive digest (the UUID is bound by the mounted boot pair). The
  filesystem independently denies a protected generation and either of
  the two rolling roots. A stale digest cannot retire a different revision.
- Mark the slot with `EFSFREE2`, preserving its identity and placement,
  using CRC32C and two copies. Write, flush and verify the other copy
  before touching the last known live copy. A valid tombstone defeats a
  matching live mirror; a lost/torn first marker leaves the original pin.
  An unreadable descriptor or an impossible combination disables writes.
- Before a reclaimed slot's metadata bank is overwritten, both copies of
  its tombstone are checked or repaired. The new immutable tree is written
  and flushed, then read back and hashed, before publishing copy 0 and
  then copy 1. In this ordered transition only, a live copy 0 with a
  higher generation supersedes the previous copy 1 tombstone. Other
  conflicts fail closed. An uncertain write always requires remount. On a
  writable remount, a single or transitional descriptor must survive a
  flush before it can justify reclamation; it may still be in cache.
- Retirement itself changes only the descriptor blocks, not the archived
  bytes. Payloads can be reused by either allocator only when neither a
  live root nor another archive references them. Tombstones are not
  secure erasure and overwriting a slot loses its old retirement receipt.

## Verification

```
make -j8 OUT=build-m37 check-pin-recycle check-bootfs check-efs
```

QEMU with native NVMe tests full catalogs on both sector geometries (4 KiB
for promotion and 512 bytes for watchdog rollback). It checks byte-for-byte
no-write refusals for selected and historical roots, a degraded journal,
and bad historical state; cold retry after a valid retirement is also
write-free. The independent host inspector identifies retired slots and
exports the verified baseline/candidate capsules after reuse. Host
fault-injection tests cut every write/flush in retirement and reuse
(including one-mirror repair before publication), verify the surviving
versions after remount, and prove a retired extent becomes available
for a new streamed write.

This is an exclusive, fixture-driven maintenance operation. No live
worker-facing unpin, automatic orphan deletion, general update installer,
authenticated disk format, or physical-media testing is included.
``check-pin-recycle`` uses disposable QEMU image files.
