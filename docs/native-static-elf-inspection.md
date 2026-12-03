# Static ELF from storage: validation first

This is the first slice of [loading native programs from storage](future-systems-plan.md#f2-running-programs-one-native-execution-model-l).
It reuses the bounded planner in `guest/runtime.c`, rather than introducing a
second ELF parser. The existing embedded-image entry point keeps its policy.

`gu_rt_inspect_static` accepts a complete, immutable byte span of at most
4 MiB and returns the entry address, mapped program-header table address,
number of load segments, and total image pages. This does not read a path,
map pages, run code, start a worker, or grant a capability. On refusal it does
not change its output. The 4 MiB input cap is independent of the existing
guest image window at `0x60000000` through (not including) `0x60400000`.

The deliberately small profile is little-endian x86-64 ELF64, SysV ABI
version zero, `ET_EXEC`, with at most 32 program headers. Only `PT_LOAD`
and a single RW, non-executable `PT_GNU_STACK` declaration without a size
override are admitted. Segment ranges and page alignment are checked
before use. Load pages may not overlap or be both writable and executable;
the mapped program-header table must be read-only and the entry point
must be inside file-backed executable bytes. Section headers are not used
to build mappings. Interpreters, dynamic linking, TLS, PIE, and other
program-header services are not supported.

The native controller can now inspect an explicitly selected committed
regular file:

```text
elf check /work/bin/native.elf
```

The resident opens one immutable file lease, reads the 64-byte ELF header
and at most 1,792 bytes of program headers, then closes the lease on
success or refusal. There is no 4 MiB RAM copy. The limit applies to
the declared file size, not the amount read. Paths outside `/work/`
and directories are refused. This command is not exposed to a worker;
it returns only layout metadata, reads no segment payload and declares
`executed=no`. It neither publishes nor modifies files. If a sealed RAM
workspace is still holding the single read lease, the command reports
`workspace-busy` and leaves the draft intact.

A valid layout is not authorization. A later launch must retain the
same verified image bytes instead of reopening a mutable path, account
for and seal the mapped pages, and use an explicit startup capability
profile. This change does not add a disk loader or claim that arbitrary
native ELF files can run.

```sh
make check-guest-native-bootstrap
```

The existing ASan/UBSan gate reads a freshly linked native ELF from disk,
checks the new summary against the established mapping fixture, and verifies
the refusal and size-bound cases without executing an input file.

`make check-guest-native-abi` also boots Q35 at both NVMe sector sizes,
inspects the linked file from EidolonFS, checks refused paths, proves
inspection did not launch it or change the disk, and repeats after reboot.
