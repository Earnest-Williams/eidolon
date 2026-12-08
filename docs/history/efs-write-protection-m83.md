# M83: Write-protected recovery media

This covers the write-protected media acceptance test in revision 10
and item 5 of the integration list. It does not change the controller
or the broker and does not mark their integration complete.

## Contract

- An adapter that exposes already-durable reads may have no write or
  flush callback. EidolonFS can mount it without issuing a flush.
  Mounting it does not grant publication or checkpoint authority.
- A writable adapter must supply a flush callback. An adapter that
  exposes writes but omits flush is rejected before any block reads.
- A device that supplies a flush must fence the selected root. A
  failed flush does not become a read-only mount. The caller gets
  EFS_IO with the recovery-fence reason and must remount.

Absence of both write and flush remains a trusted adapter assertion
that the read data is already durable. Removing those callbacks from
a volatile source does not make its bytes durable.

## Acceptance

The sanitized host test creates a known-durable generation and makes
a newer root visible only in the simulated writable device's cache.
It refuses the writable recovery mount when the fence fails and
rejects the same writable adapter with its flush callback removed.
The test separately persists the known-durable generation in a host
file and reopens it through a real O_RDONLY descriptor. The host rejects
a write to that descriptor; EidolonFS mounts without flush, reads
only the known-durable generation, refuses publication and checkpoint,
and verifies the image is byte-for-byte unchanged on remount.

The full `check-efs` suite also exercises the existing writable Q35
profiles. The dedicated write-protection test verifies the filesystem
adapter contract on the host, not the read-only flag of a physical NVMe
namespace or a QEMU write-protected boot device.

Reproduce with `make OUT=build-m56 MACHINE=pc-q35-7.2 check-efs`.
See [verification](../../evidence/m83-efs-write-protection/verification.txt).
