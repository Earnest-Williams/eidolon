# M54: Native executable ABI for the Luau port

Includes the M54.1 review and hardening. See the [M54.2 performance pass](native-abi-performance-m54.2.md) for subsequent changes.

M54 adds the first boot-tested piece of the move off the Linux runtime:
a freestanding C executable enters an Eidolon ring-3 sandbox directly.
It does not use glibc, a Linux startup stack, or the Linux personality.
It is a separate `guest-native-abi` build profile. The executable in
this profile is an ABI fixture, **not a native build of Luau**. Current
Luau and its package workflows still use the existing ring-3 Linux
compatibility personality.

The loader validates the entire ELF layout before touching mappings.
It requires a read-only program-header table, non-overlapping load
pages, a file-backed executable entry and a non-executable stack
declaration for native programs. Code pages are separated from
writable data and an NX stack. The CPU enters the ELF's C entry point with the x86-64
SysV stack alignment and an otherwise zeroed register frame. There is
no argv, envp, auxiliary vector, dynamic interpreter, or TLS. The
profile neither maps nor links the Linux personality. An accidental
Linux syscall causes a worker fault, with no compatibility fallback.

The small `guest/native_user.h` library gives the eventual port bounded
native page map, query and unmap calls, serial input/output, scoped
storage, exit status, basic memory functions and a single-threaded
nonlocal jump for protected calls. The anonymous window is 40 MiB
and pages are RW/NX and freshly zeroed on mapping. One native map
can cover at most 2 MiB. A worker may map a total of 40 MiB before its
next input request; clearing a mapping does not refund the zero-fill
budget. This bounds memory initialization done in the supervisor
while its user timer is paused. There is no general
malloc implementation yet; the runtime API exposes pages. The jump
helper restores the saved integer registers, stack, and x87/SSE
control state. It is not a C++ unwinder and does not save Linux
signal state.

The console fixture runs under the existing `/work` storage scope.
`save TEXT` seals a draft but never publishes it. The controller must
still commit. Nonzero exit, fault, or timer expiry revokes the draft.
The controller refuses checked package activation in this fixture
profile because it has no Luau VM to perform the check.

## Verify

```sh
make -j8 OUT=build-m54-review check-guest-native-abi check-guest-native-bootstrap \
  check-guest-luau check-guest-package-deps check-guest-package-inspect \
  check-guest-worker check-efs-host
make -j8 OUT=build-m54-review-repro guest-native-abi
cmp build-m54-review/guest/native-user.elf build-m54-review-repro/guest/native-user.elf
cmp build-m54-review/guest-native-abi/BOOTX64.EFI build-m54-review-repro/guest-native-abi/BOOTX64.EFI
```

The sanitized host test checks ELF header, range, entry and stack
validation and confirms refusal leaves the existing state unchanged.
On both emulated NVMe sector sizes the test checks CPL3 entry, data and
BSS reset, map bounds and permissions, zero-fill after remapping,
per-input map allowance and reset, bounded serial input, nonlocal
recovery including floating-point control, invalid opcode/timeout
revocation, checked-install
refusal, and a scoped save surviving cold boot. The artifact audit
checks for unresolved symbols, a dynamic interpreter, runtime TLS
and a personality reference. The reproducibility check is two build
directories on the same Linux host, not a cross-host toolchain claim.

## Continue the Luau port

```sh
python3 tools/luau_native_link_inventory.py \
  --luau ../.eidolon-toolchain/luau-0.748 \
  --guest-object build-m54-review/guest/luau-user.o \
  --native-elf build-m54-review/guest/native-user.elf
```

The inventory records actual unresolved symbols before linking a
runtime and marks the ones already defined by the native fixture.
It does not claim that the VM links or that the shim implements the
remaining symbols. The VM-only build still needs a pinned math, formatting and
numeric conversion implementation and C++ guard/unwind support.
Do not stub those operations merely to get a link. The next useful
test is executing a trusted host-compiled Luau chunk in this native
profile, followed by bringing across the source compiler and its C++
dependencies. Keep the current Luau profile as the regression baseline.

See [M54.1 test evidence](../../evidence/m54-review/verification.txt)
and the [original M54 run](../../evidence/m54-native-abi/verification.txt).
