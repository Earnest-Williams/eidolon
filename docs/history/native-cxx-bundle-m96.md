# M96: Bundled native Luau C++ runtime archives

The native Luau compiler already linked against three pinned static
archives from the GCC 14 x86-64 Linux toolchain. M96 includes those exact
binary archives in the source ZIP:

- `vendor/native-cxx-gcc14/libstdc++.a` (C++ standard library and ABI)
- `vendor/native-cxx-gcc14/libgcc_eh.a` (exception unwinder support)
- `vendor/native-cxx-gcc14/libgcc.a` (compiler runtime support)

They come from the M95 reference build's Debian GCC 14.2.0-19 installation
and match the existing M95 [SHA-256 pins](../../vendor/native-cxx-gcc14.sha256).
The normal build validates the included archives, including on an
incremental invocation, and has no automatic system-library fallback.
The release gate audits the native linker map after two builds.

This is a bundle of the exact existing runtime **binaries**, not a switch
to another C++ implementation or a source bundle of GCC. It does not
bundle the compiler, system headers, or linker. An independently built
matching EFI image on a second host is still unverified. This bundle
makes only the three static archives independent of what is installed on
the build machine.

Use `make verify-native-cxx-runtime` to validate the inputs and
`make OUT=build-m96 MACHINE=pc-q35-7.2 check-guest-native-source` to
build and exercise the normal native image with QEMU. See
[focused evidence](../../evidence/m96-bundled-cxx/verification.txt).
