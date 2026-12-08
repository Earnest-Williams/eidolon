# Native Luau C++ runtime migration: acceptance plan

**Status at M95:** existing archive-pin checks and same-host repeat builds
remain in force. The LLVM C++ runtime is not yet vendored, linked or
independently reproduced.

A native-source link map on the current reference build shows dependencies
on both libgcc's exception unwinder and libstdc++'s standard library and C++
ABI. The latter is not just exception support: the linked archive pulls in
string and stream/formatting support, hashing for standard containers,
random-number and error support, and runtime allocation. Replacing just
libgcc_eh and a few `__cxa_*` symbols cannot make this guest independent
of the host C++ archives or headers.

Build an explicit comparison profile first:

1. Pin one coherent upstream LLVM release's libc++, libc++abi, libunwind
   and, if referenced by that link, compiler builtins. Retain source
   digests and notices. Build the runtime against the pinned musl guest
   headers and an explicit compiler/linker toolchain, not the host's
   glibc C++ headers. Keep the existing profile as the control while
   doing this.
2. Replace the GNU-specific `_dl_find_object` and pthread compatibility
   glue only after verifying what the alternate runtime actually needs.
   In particular, make the unwinder find the one immutable guest ELF's
   unwind data without a dynamic loader or host TLS, and demonstrate
   correct exception propagation through parser frames. Do not remove
   exceptions as a substitute for getting unwinding right.
3. Inspect the guest link map for unintended host archives and runtime
   symbols. Boot both sector sizes; cover valid source, nested parser
   errors and subsequent REPL recovery, OOM, stored source and packages.
4. From the same immutable source snapshot, compare the ELF and EFI byte
   hashes on two independently provisioned hosts with the recorded build
   inputs. Two directories or two builds on this host do not satisfy the
   cross-host requirement. Reuse the [native build receipt tooling](history/native-build-reproduction-m67.md)
   once it can record the alternate inputs rather than requiring the GCC
   archive pins.
