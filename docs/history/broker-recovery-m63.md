# M63: Resolve uncertain writes from durable receipts

After EidolonFS reports uncertain publication, the resident broker returns
`retry` and stops the current ring-3 storage service. It does not run that
service past the failed commit or automatically submit the mutation again.

On a later request the resident side can attempt one remount. A failed
mount, including a failed durability flush, means `storage`, not
`absent`. Once the filesystem is fenced, the multi-client profile
checks the durable namespace registry against the live clients. A
successful service reprobe advances the epoch, making old file handles
stale without changing durable request identities. The normal receipt
lookup can then prove that the request published, or report that it did
not. A request already recorded under the same identity does not write
again; the same identity with different data is a conflict. A replacement
service that cannot be verified stays offline.

This covers the broker's ordinary append/publication path. It does not
change the on-disk format, implement controller reset, or change the
separate recovery policy for supervisor-driven namespace rotation.

## Verification

The dedicated test images simulate two device outcomes using the real
Q35 NVMe path underneath:

1. The prepare flush fails before the new superblock is written. The
   first recovery fence also fails. After a successful fence the old
   generation is readable, the receipt is absent, and an explicit retry
   publishes it exactly once.
2. The new generation is durably flushed, but the fixture reports a
   failed acknowledgement. The first recovery fence also fails. After
   a successful fence the new receipt is readable, and an explicit retry
   leaves the file and generation unchanged.

Both cases check stale pre-recovery handles, idempotency in the live
session, the resulting bytes and generation with the host inspector,
and cold replay using the ordinary broker image. They run at both
512-byte and 4 KiB NVMe logical sector sizes. Fault hooks are not included
in ordinary broker builds.

```sh
make OUT=build MACHINE=pc-q35-7.2 check-guest-broker-flush \
    check-guest-broker check-guest-broker-files check-guest-broker-multi
```

See [QEMU evidence](../../evidence/m63-recovery/qemu-broker.txt).
The fixtures model reported I/O failure at the block callback, not a
hardware timeout or outstanding DMA after a controller reset. Native
Luau is not yet connected to this broker. No physical hardware was tested.
