# M50: Luau Linux ABI personality in ring 3

Eidolon ran the Luau shell, compiler, VM and package checks in an
isolated user task before M50. That task's static glibc executable
still relied on a Linux syscall shim in the supervisor. M50 moves
the whole shim, including the construction of the Linux startup
stack, into an unprivileged personality in the same sandbox.

The current `eid` keeps its normal commands and capabilities.
This release does not replace glibc or libstdc++ with an Eidolon-native
C/C++ runtime. There is no Linux kernel and no generic Linux ABI
promise. The original M40 ELF is a compatibility regression fixture;
the current shell has still more functionality than that ELF.

## The boundary

| Runs in ring 3 | Remains in ring 0 in this prototype |
| --- | --- |
| Luau compiler, VM, libraries, REPL and stored scripts | ELF segment loading, page tables, trap entry, CPU time, fault revocation |
| `require` compilation/evaluation and package health expressions | Catalog and object integrity, storage scopes and the separate authority to publish |
| Linux startup stack, syscall decoding, Linux flags and errno, stdio policy, synthetic stat, limits and thread identity | Native checked page-range query, map/unmap, write-permission reduction, one-time TLS base and bounded console output |
| Debug accounting of unsupported Linux calls | Generic user-exception delivery and resume |

The supervisor maps the personality as RX, with its event page and
separate stack RW/NX. It supplies bounded ELF entry and segment-table
information. The personality checks that it is executing at CPL3,
builds the startup stack and asks the supervisor to enter the ELF.

Fast system calls stay disabled. If the application raises an invalid
instruction exception from executable application memory, the
supervisor saves the trusted frame and delivers an event. It does not
inspect the instruction or know any Linux syscall number. The
personality recognizes a Linux syscall instruction, applies the
small compatibility policy and, when needed, makes native requests
for protected operations. Unknown syscalls return ENOSYS. Other
invalid instructions are returned as original guest faults rather
than silently accepted. The supervisor allows one event at a time.
It restores the saved state, accepts a bounded user RX continuation
and specific result registers, and never takes privilege, flags or
a segment selector from the event page.

The personality is compiled as its own freestanding RX blob and runs
against the same CPU and trap budget as its program. It is part of that
program's address space, not an independent isolation boundary from
it. The mapping checks and fixed console mailbox do not let the
personality refer to supervisor memory or acquire filesystem
publication authority. The M48/M49 codec task temporarily replaces
these user mappings when it is called, and restores them before
returning to the shell.

No timesharing feature, full POSIX library, network interface, kernel
native Luau build, or complete ring-3 filesystem service is implied.
A native Eidolon C/C++ runtime and reproducible builds across distinct
host toolchains remain separate work. The M50 check compares the
current ELF with the previous normal ELF on the same host as an
additional regression check.

## Verification

The probes use Q35 with 512-byte and 4,096-byte emulated NVMe sectors.
They are test-only and are not exposed by the normal shell.

```sh
make -j8 OUT=build-m50 check-guest-luau check-guest-packages \
  check-guest-package-health check-guest-package-objects \
  check-guest-package-codecs check-guest-package-recode \
  check-guest-worker check-guest-broker-multi check-efs-host
make -j8 OUT=build-m50-probe GUEST_RT_PROBE=1 GUEST_RT_DEBUG=1 check-guest-ring3
make -j8 OUT=build-m50-cut GUEST_PKG_TEST=1 check-guest-package-codecs \
  check-guest-package-recode check-guest-package-health
```

The probe tests the actual Linux register/result convention, unsupported
calls, refused pointers, zero-fill on remapping, no executable anonymous
mapping, and revocation on an ordinary invalid instruction or an event
reply outside its context. In the debug build the unsupported-call
summary originates in ring 3 on the normal Linux exit path. A hard
revocation need not run a user's exit diagnostics.

For the optional historical regression, use an existing trusted
original M40 `luau.elf` rather than rebuilding it for the test. The
hash and tested output are recorded in the evidence.

```sh
make -j8 OUT=build-m50-legacy GUEST_LUAU_ELF=/path/to/original/m40/luau.elf \
  check-guest-ring3-legacy
```

See [M50 commands and logs](../../evidence/m50-ring3-luau/verification.txt).
