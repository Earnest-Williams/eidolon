# Candidate assembly: next acceptance boundary

M7 proves reproducible logical requirements, not a build driven by those
requirements. Keep three outputs distinct:

1. The canonical, address-independent hardware recipe.
2. A build manifest binding that recipe, the ordered component/source or
   object digests, a compatible handoff ABI, exact toolchain/options, and
   the resulting PE digest. Keep host paths, PCI addresses and timestamps
   out of the identity. The project already links with `/timestamp:0` and
   compares exact PE bytes across two output directories; keep that known
   behavior unless the build recipe changes.
3. A boot record demonstrating the candidate really ran after firmware
   handoff, with a compiled-in input/build identity and the selected
   artifact digest. The identity must also be in the manifest so a log
   cannot stand in for an actual candidate. Do not try to embed the
   finished image's own digest in its bytes. Have the selector hash the
   finished PE and report that identity separately.

A first host-driven build can prove that the exact emitted recipe selects
and links real components (and omits the optional object from the base
image). It does not prove in-guest assembly. Test both recipes, repeat
with independent build paths, and run the resulting PE in QEMU. An
unknown component, version/digest mismatch or ABI mismatch must not
produce a candidate eligible for a trial. In-guest assembly and durable
staging are separate proofs.

## Keep installation identity separate

A reusable cell can serve many disks. The build manifest must not grant
authority to write any of them. Today the EFI selector finds a unique
labelled fixture by Block I/O, while the post-handoff test driver still
accepts a fixed PCI slot and generic fixture tag. Before supporting
portable trial-state writes, give the expected installation/volume an
explicit identity that survives handoff. Firmware and native discovery
must agree. Validate before reading trial state as authoritative or
writing any recovery metadata. Refuse on missing, unreadable, or
ambiguous identity rather than choosing the first compatible device.

The VirtIO device ID command can provide a bounded, explicit QEMU serial
for fixture diagnostics, but a serial is neither authenticated nor a
volume identity. It can be empty or duplicated; do not use it on its own
to authorize writes. At a minimum, provision an expected volume identifier
over a trusted path and compare against the on-disk metadata, and make
cloned/conflicting IDs a refusal case. Neither this identifier nor the
runtime address belongs in the build recipe.

Acceptance before shipping movable-disk staging: attach two compatible
disks with distinguishable sentinel contents; swap their addresses
without changing the recipe, reopen the same backing images, and verify
byte-for-byte that only the expected volume's allowed sectors changed.
Repeat with the expected volume absent, duplicated and unreadable. Assert
no writes on either backing image in all refusal cases, including before
handoff. Pair this with the existing watchdog and state verification only
after device identity is unambiguous.

References: [VirtIO 1.3](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html),
[QEMU VirtIO implementation](https://raw.githubusercontent.com/qemu/qemu/master/hw/block/virtio-blk.c),
and [SLSA provenance model](https://slsa.dev/spec/v1.2/build-provenance)
(as a reference, not a compliance claim).
