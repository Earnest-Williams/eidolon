# M48: Decode package objects outside the seed

The `guest-package-codecs` Q35 profile reads the M47 SHA-256 object
pool with three physical envelopes. The manifest and object path
still name the decoded bytes. The pool remains `whole-v1`; there
is no sub-file chunking or change to EidolonFS's disk format.

| Envelope tag (eight bytes) | Stored bytes after the length field |
| --- | --- |
| `EIDOBJ1\0` | The raw bytes, exactly the declared length. |
| `EIDOZER\0` | None. The decoded bytes are all zero. |
| `EIDOLZ4\0` | One independent [LZ4 block](https://github.com/lz4/lz4/blob/dev/doc/lz4_Block_format.md), no frame or dictionary. |

Every envelope has the same eight-byte little-endian decoded length
after its tag. The zero wrapper still consumes its normal envelope
allocation on the existing EFS format; it does not allocate data for
the decoded zero bytes themselves. Raw M47 objects remain readable.
Older M47 readers do not read the two new wrappers.

New installs write raw or zero. This milestone reads and verifies
LZ4 objects, including reuse on checked install, from prepared inputs;
it does not choose when to encode a nonzero object with LZ4 or switch
an existing object's representation. The QEMU harness prepares LZ4
objects with the upstream reference implementation and a different
literal-only encoding to exercise the same content ID.

## Boundary

The resident kernel selects the object by decoded SHA-256. It first
checks the descriptor, encoded byte limit, and declared length against
the manifest. A separate freestanding ring-3 task decodes zero or LZ4
into a private bounded buffer; the task has no storage or publication
capability. The input mapping is read-only, the output is non-executable
and limited to the declared output size by the decoder, and the
caller's user mappings are kept out of the decoder's address space.
The only accepted trap result is a completed decode with the requested
byte count. The resident checks that count before hashing, verifies the
hash before exposing any bytes, and refuses failure, never returning
a partial decode to the reader. Each job is time-bounded by the APIC
and restores the caller's saved context.

The limit is 65,536 decoded bytes and at most 65,809 stored LZ4
bytes. The boot path itself does not depend on the decoder. This
separate profile demonstrates the boundary; it does not move the
general filesystem engine out of the kernel or provide the full
portable recovery image.

## Verify

The host reference test needs the upstream shared LZ4 library
(`liblz4-1` on Debian-family hosts, `lz4-libs` on Fedora).
Eidolon itself does not link that host library.

```sh
make -j8 OUT=build-m48 check-guest-package-codecs
make -j8 OUT=build-m48-timer GUEST_PKG_TEST=1 check-guest-package-codecs
```

The host checks 102 upstream/literal vectors through 64 KiB against
both decoders. Both Q35 sector sizes verify raw, zero and LZ4 reads,
a separate encoding with the same manifest binding, excessive
expansion refusal, explicit rejection of a short decode, a decoded
hash mismatch, failed-install generation stability, and a cold boot.
The fixture-only `codecspin` command drives a real APIC timeout
inside the codec task. A timed-out install publishes nothing, and a
timed-out read fails without killing its Luau session. A retry from
that same session succeeds.

Next: write a new encoding to a separate allocation, verify its
decoded identity, then publish the index switch atomically. Arrange
for a reader already holding the old allocation to finish safely;
pins still name logical content. Neither idle recompression,
reclamation, SIMD tuning nor accelerators are included here.
