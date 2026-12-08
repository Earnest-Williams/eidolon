# M67: Fresh native Luau build reproduction

The native Luau ELF uses vendored Luau and musl sources, pinned source
archive hashes, and a pinned set of GCC 14 runtime archives. The native
ELF audit is a build prerequisite. The musl recipe now uses the selected
`HOST_CC`, rather than discovering its own C compiler independently.

The new reproduction check copies the build inputs into an empty source
tree and creates a fresh output directory. It fixes locale, time zone,
source-date epoch, and temporary/home directories; ambient compiler and
Make flags are not inherited. It verifies the GCC archive pins before
starting the build. It records the source snapshot, GCC system header
search-tree fingerprints, compiler/assembler fingerprints, launcher
fingerprints and tool versions, and SHA-256 for the resulting ELF and EFI.

These records describe the observed environment. They are **not** a
hermetic toolchain bundle, attestation, or full dependency closure.
In particular, a tool launcher may load other binaries or libraries.
Installed GCC C++/system headers and the LLVM/binutils environment still
come from the build host. The Linux compatibility Luau ELF is not
covered here.

## Reproduce or compare

Run with Python 3.11+, Make, GCC and the recorded GCC 14 x86-64 archive
set, Clang and LLD, GNU binutils, and the usual source-build tools on PATH.
Use directories with sufficient free space. On a second supported build
host, unpack the same source release and copy the first JSON receipt.

```sh
python3 tools/check_native_build_repro.py --work-dir /tmp \
  --receipt native-a.json --log native-a.log --jobs 5
python3 tools/check_native_build_repro.py --work-dir /tmp \
  --receipt native-b.json --log native-b.log --jobs 3 --compare native-a.json
```

Comparison requires equal source snapshot hashes and equal ELF and EFI
hashes. It separately reports whether the observed toolchain fingerprints
match, without treating a toolchain match as proof of equal output.
Only the receipt and build log remain after the temporary tree is removed.

## Proven here

Two fresh source and output trees, different checkout paths and different
parallel job counts, on **one Debian 13/x86-64 build host**. Both artifacts
matched byte for byte by SHA-256. The native source/REPL smoke test used
the matching EFI hash and ran on both QEMU NVMe logical sector sizes.
No independent second host, Fedora-native reproduction, compatibility ELF
reproduction, or physical-device result is claimed.

See [comparison](../../evidence/m67-native-build/verification.txt),
[receipt A](../../evidence/m67-native-build/first.json),
[receipt B](../../evidence/m67-native-build/second.json),
[CLI comparison](../../evidence/m67-native-build/compare-command.txt),
and [native smoke test](../../evidence/m67-native-build/qemu.txt).
