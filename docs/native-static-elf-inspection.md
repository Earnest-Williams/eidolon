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

The next slice should read one explicitly selected regular file from an
immutable EidolonFS view under a size budget. Inspection and any later
execution must refer to the same bytes rather than re-opening a mutable
path. A valid layout is not authorization: frame accounting, page sealing,
the startup ABI, and capability grants still belong to the controller.
This change does not add a disk loader or claim that arbitrary native ELF
files can run.

```sh
make check-guest-native-bootstrap
```

The existing ASan/UBSan gate reads a freshly linked native ELF from disk,
checks the new summary against the established mapping fixture, and verifies
the refusal and size-bound cases without executing an input file.
