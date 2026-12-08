# M55: Luau VM on the native Eidolon ABI

`guest-native-luau` boots the actual Luau 0.748 interpreter directly
in ring 3. It does not link glibc, libstdc++, or the Linux personality,
and has no dynamic loader or runtime TLS. It uses selected numeric,
string and formatting routines from the pinned musl 1.2.6 source
archive. The program does not use musl process startup, Linux syscalls,
or the host OS for console, storage or memory.

The build verifies the two source archives, compiles the VM without
C++ exceptions, and links Luau's protected calls to Eidolon's native
nonlocal-jump implementation. The loader uses separate RX, R/NX and
RW/NX segments. The entry point runs the static VM initializers,
keeps Lua allocations in a 4 MiB arena, and uses native console,
publication, fault and time-budget services. Numeric locale is fixed;
the internal VM counters and default non-cryptographic PRNG seed use
the TSC. They do not implement wall time or expose the Luau OS library.
(M98 later added both to the native source image: see
[kernel time and entropy](native-time-entropy-m98.md).)

## Run it

```sh
make -j8 OUT=build-m55 check-guest-native-luau check-guest-native-abi \
  check-guest-native-bootstrap check-guest-luau check-guest-package-deps
```

Use GCC/G++, Clang/LLD, GNU binutils, make, Python, and the same OVMF
and QEMU setup as the earlier x64 profiles. The native profile
builds its pinned Luau and musl sources from the repository archives.
The host-side Luau compiler generates the four fixtures, which
are embedded in the guest executable. It is not linked into the guest.

At the Eidolon controller, enter `eid` to start the fixture console.

- `run`: execute the typed-source fixture compiled on the host,
  including closures, tables and allocation, math, and number formatting.
- `save`: execute it and seal a scoped draft containing the numeric
  result. To persist a successful draft, `exit` then `commit` at the
  controller. `read` opens the stored result on a subsequent boot.
- `fail`, `spin`, and `oom`: exercise Luau's protected error, APIC
  soft deadline and allocation-limit paths. After any of these, exit
  revokes the draft rather than handing it to the controller.

This is a **native VM milestone**, not yet a replacement for `eid`'s
full Luau shell. It accepts only trusted bytecode embedded at build
time, not typed Luau source or bytecode read from disk. There is
no native source compiler or checked-package execution in this
profile. The existing Luau shell and package workflow are unchanged.

## Supply and verification

The musl pristine tarball is the 1.2.6 orig archive in the
[Debian source pool](https://deb.debian.org/debian/pool/main/m/musl/).
Its SHA-256 matches Debian's 1.2.6-2 source descriptor and is recorded
in `vendor/SHA256SUMS`. The upstream license is inside that archive.
The Luau version and license are unchanged.

The test audits the native ELF for unresolved imports, dynamic/TLS
segments and Linux syscall instructions, and checks that the EFI's
kernel object does not reference a Linux personality. QEMU exercises
actual VM output, protected failure and cold persistence on both
512-byte and 4,096-byte emulated NVMe. See the [test evidence](../../evidence/m55-native-luau/verification.txt).
