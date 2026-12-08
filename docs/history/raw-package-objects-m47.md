# M47: One raw package payload, many installed versions

The new `guest-package-objects` Q35 profile stores each distinct
installed package payload once in a content-keyed object index. A
package version's canonical manifest already names each file by decoded
length and SHA-256. This profile uses those entries as the references;
it does not create duplicate payload files in the version's directory.
The older copied-payload package profile is kept as a regression target.

The pilot is above the existing EidolonFS path and CoW transaction
layers. It does not add shared block ownership, general filesystem
deduplication or a new EidolonFS disk format. The operator's intake
files in `/work/inbox` are independently owned staging inputs and are
not deleted or deduplicated by installation.

## Object identity and publication

- `/obj/.pool` is a versioned descriptor. It fixes `whole-v1`
  (one object per file) and SHA-256 for this package pool. The reader
  refuses incompatible or unknown descriptors. A future chunked pool
  must fix its boundary algorithm and parameters before ingest.
- `/obj/<64 lowercase hex digits>` is the index entry and currently
  also the storage file. No catalog or manifest contains a disk
  address or a hash of the physical encoding. This pilot uses an
  eight-byte `EIDOBJ1\0` raw-envelope tag, an eight-byte little-endian
  decoded length, and then the raw bytes. The controller checks exact
  length before hashing. If an entry exists, the installer verifies its
  decoded hash and checks its exact equality to the supplied input
  before reusing it.
- The controller publishes any new objects, the exact version manifest
  and active catalog via one EFS generation. The checked installer
  resolves the actual draft, including new objects, through the
  existing read-only guest health runner. A preparation-fence hook in
  a test-only image permits a power cut before the new root is visible.
- `remove NAME VERSION` in this profile retires a non-active version
  by removing its manifest. Its empty version directory prevents reuse
  of the label. The command never deletes object bytes; old readers
  and retained roots have not yet been integrated with a collector.
  To retire an active version, first select a different installed
  version. This is not a migration utility for old package catalogs.

## Verify

```sh
make -j8 OUT=build-m47 check-guest-package-objects
make -j8 OUT=build-m47-cut GUEST_PKG_TEST=1 check-guest-package-objects
```

The harness uses QEMU/OVMF and native emulated NVMe in 512-byte and
4 KiB logical sector geometries. In two distinct versions, the same
9 KiB Luau entry resolves to one installed object, alongside a distinct
auxiliary object for each version. Each selected version runs in a
fresh QEMU process. The harness verifies rollback, active-version
protection, removal and a cold boot of the survivor. It independently
exports the selected manifest, catalog and decoded bytes and verifies
the object IDs. The test-only image kills QEMU after preparation of
the second publication. The old catalog and references survive and
the second version's unique object is not in the selected index until
the same command succeeds on retry. A malformed decoded length is
refused. No physical disk image comparison is used for this proof.

## Next

Add zero and bounded LZ4 decoding outside the seed before considering
background re-encoding. The resident verifier must reject a wrong
decoded length before hashing, and only pass exact verified bytes.
Exercise excessive expansion and CPU timeout in the worker. Later
transactional re-encoding must keep a reader on the old allocation
valid until it releases that allocation; content identity and logical
pins must not depend on the stored encoding. No codecs, re-encoding,
sub-file chunking, or collection are included in M47.
