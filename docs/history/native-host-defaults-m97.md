# M97: Isolate the native build from host compiler defaults

Native Luau links against the guest runtime, not glibc. When host glibc
headers see a host-defined fortify macro, their wrappers can emit references
to glibc-only checked functions. Those functions are not in the guest
runtime. This change undefines the macro in the native guest C/C++ glue,
Luau VM and source compiler compile commands. The existing stack-protector
setting and bundled runtime archives are unchanged.

The gate builds the native image in a separate output tree using executable
wrappers that prepend `-D_FORTIFY_SOURCE=3` and
`-fstack-protector-strong` before the usual arguments. Separate wrapper
paths preserve the Python drivers' single-executable compiler interface.
The forced build runs the normal native ELF audit at link time and must
match the normal build's ELF and EFI byte for byte.

The wrappers cover the Luau VM, compiler and guest glue. The musl recipe
also uses the C wrapper but uses musl headers and separate CFLAGS. The
broker images, object codec, assembly stubs and EFI/kernel objects use
explicit Clang cross-target commands, outside the host GCC default
injection. The final EFI byte comparison still covers those components.

Run `make MACHINE=pc-q35-7.2 check-release-native-host-defaults check-guest-native-source`.
See [focused evidence](../../evidence/m97-native-host-defaults/verification.txt).
This is a controlled same-host check, not independent-host reproduction.
