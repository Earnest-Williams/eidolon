# M49: Transactional replacement of stored object encodings

`guest-package-recode` is a Q35 pilot. It adds an explicit controller
operation to the M48 package pool. The decoded SHA-256 is still the only
object key. Package manifests, the active catalog, and the pool's fixed
`whole-v1` profile do not change during replacement.

## Operator workflow

At the trusted serial controller, run `recode SHA256 LABEL`. The
64-lowercase-hex digest names an existing package object. The candidate
is a complete M48 envelope previously committed as `/work/recode/LABEL`;
the label may contain 1–32 lowercase letters, digits or hyphens. The
pilot does not provide an encoder. The QEMU fixture uses the host
reference LZ4 encoder and a valid literal-only encoding.

The controller verifies the source object's decoded bytes and obtains
their length. It reads the bounded candidate and stages it as RAM dirty
pages in a transaction scoped to `/obj`. The same reader used by packages
verifies the staged decoded length and SHA-256. A failed decode, a
mismatched length or hash, or a decoder timeout discards the draft
before any replacement write. A sealed worker draft blocks the command.
The work file is not removed by this operation.

On success EidolonFS writes CoW data and tree blocks, flushes, then
publishes the alternate superblock and flushes again. A fresh reader
resolves the new allocation at the same content key. No package path,
manifest or catalog entry is rewritten logically; the filesystem does
write a new metadata generation. The boot path remains raw and is not
exposed to this package-pool command.

## Reader lifetime

`object-hold SHA256` opens one bounded, resident read lease and reads
only the envelope header. The held reader stores no payload. Its
internal mount-local token retains just the committed file's extent
map, independent of the two rolling roots. Both ordinary allocation
and the contiguous streaming allocator exclude those extents. The
lease serial and extent metadata are not exported as a capability or
persisted as a pin. Closing removes that extra allocation constraint;
any extents still reachable from the filesystem's roots remain
protected. On remount, or after an uncertain commit, old tokens fail
closed. A live application-level read does not survive a machine
restart; the durable filesystem generation does.

`object-check SHA256` starts a fresh verified read and reports its codec.
`object-finish` resumes reading from the held file after its header and
checks decoded identity before releasing it. `object-drop` releases it
without finishing. These commands exercise the prototype synchronously
from the controller; no new parallel scheduler or worker-facing handle
API is implied. At the content layer, pins continue to name decoded IDs;
existing low-level EidolonFS recovery roots retain their own historical
allocations. The pilot does not add content-aware snapshot GC.

## Verification (QEMU only)

```sh
make -j8 OUT=build-m49 check-guest-package-recode check-efs-host \
  check-guest-package-codecs check-guest-package-objects check-guest-package-health
make -j8 OUT=build-m49-cut GUEST_PKG_TEST=1 \
  check-guest-package-recode check-guest-package-codecs
```

For both 512-byte and 4,096-byte NVMe sectors, hold the old raw object at
generation 2, switch to LZ4 at generation 3, verify a fresh read and
execute the Luau module. Publish real, unrelated worker writes at
generations 4 and 5. The original generation is no longer in either
rolling root. Resume the old reader, read the remaining raw bytes from
storage and validate its hash. Independently export the current logical
object and manifests. Cold-boot the LZ4 result and repeat the switch
with a different valid LZ4 encoding of the same bytes.

The test-only build separately verifies no generation change after a
real APIC timeout during candidate validation. It kills QEMU after
persisting the prepared replacement, before publishing the new root;
cold boot sees the old raw allocation and can retry. Host tests cover
both allocation paths and token invalidation on close, remount and
uncertain commit. See [logs and commands](../../evidence/m49-object-recode/verification.txt).

Next: measure allocated data and metadata blocks, peak space when both
encodings coexist, and actual host-visible NVMe writes before enabling
any idle policy. This pilot does not establish physical SSD performance
or endurance, production compression defaults, or general object GC.
