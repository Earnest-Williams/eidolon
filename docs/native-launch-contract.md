# M107: a stored program runs under an explicit start-up contract

[M106](native-static-elf-inspection.md) checked the layout of one committed
EidolonFS file. This milestone loads that file and runs it, so every
decision the launch needs is settled here once instead of at each call site.

## The contract

**Only the controller launches.** `run` exists in the resident command
table, next to `elf check`. No worker holds a launch request: the native ABI
has no operation that starts a program, and a launched program receives no
path, no namespace and no way to name another file. Spawning stays separate
work.

**A program gets exactly six words of start-up state.** At entry `rsp` and
`RDI` name one `gu_startup` record on the program's own stack:

| Field | Meaning |
| --- | --- |
| `version` | `1`; any other value is a refusal in the program, not a fallback |
| `argc`, `argv` | bounded argument count and the address of `argc` pointers, `argv[argc]` zero |
| `time_ms` | wall time this launch may run, enforced by the resident |
| `memory_bytes` | anonymous memory this launch may map, cumulative |
| `caps`, `ncaps` | address of a `gu_cap` table; each entry is `{kind, handle}` |

There is no environment block, no auxiliary vector, no interpreter and no
path. Registers are otherwise the zeroed frame the native loader already
establishes.

**Handles, not paths.** The capability kinds are console output, console
input, the monotonic and wall clock, conditioned entropy, and read access to
one file. A file handle is a resident object binding resolved once at grant
time; `GU_CAP_READ` serves bytes from it and never resolves a name. A
`GU_SERVICE` request — the path-based storage call the embedded images use —
is refused for a launched program, because a path is not authority.

**The default grant is console output only.** `--grant` adds to it:
`console`, `input`, `clock`, `random`, and `file:/work/PATH`.
Console output cannot be removed, so a launch cannot become silently
unobservable.

**Every launch runs inside a copy-on-write workspace.** The image is copied
from the pinned file into frames the worker leases from a fresh allocation;
writable segments, BSS, the stack and the anonymous window are private
zero-filled frames. A program therefore never maps a storage extent, and a
write can never reach a file. Only the controller publishes, and a launch
publishes nothing itself.

**Bounded budgets.** At most 8 arguments including `argv[0]`, at most 64
bytes each and 256 bytes in total. Time defaults to 2000 ms and is capped at
60000 ms. Anonymous memory defaults to 1 MiB and is capped at 40 MiB, which
is the whole anonymous window. An image may declare at most 1024 pages, the
established worker image allowance. At most two file grants and eight
handles fit in one launch.

## Pin, check, load

1. The path must be under `/work/`.
2. The resident opens one immutable file lease. The committed object's
   generation, object identity, root identity and storage lineage are
   recorded — this is the pin.
3. The layout is checked through that lease with the same bounded planner
   M106 uses, reading only the ELF header and program-header table.
4. The pin is verified again immediately before the load. A generation,
   identity or lineage that changed since the check is a refusal; the
   launched bytes are never a file the controller did not check.
5. The same lease feeds the loader. `gu_rt_prepare_read` reads program-header
   payload straight into the worker's private image frames page by page, so
   there is no 4 MiB resident copy, and the frames hold the checked bytes.
6. The start-up record is built in the program's stack from the contract
   above. Nothing is shared with the resident afterwards.

A read that stops early, a plan that does not parse, and a refused pin all
leave the image window unmapped: a refusal changes no page table and consumes
no frame.

## The command

```text
run [--grant LIST] [--time MS] [--memory BYTES] /work/PATH [ARG...]
```

`argv[0]` is the path as typed. Each refusal path has its own logged reason:

| Reason | Cause |
| --- | --- |
| `path-outside-work` | the path is not under `/work/` |
| `path-too-long` | the path exceeds the argument bound |
| `file-unavailable` | no such file, or not a regular file |
| `unsupported-layout` | the bounded planner refused the layout |
| `file-too-large` | the declared size exceeds the 4 MiB admission bound |
| `changed-since-check` | generation, identity or lineage moved after the check |
| `over-budget` | an argument, the image, the time or the memory bound |
| `invalid-option` | an option value that does not parse |
| `capability-not-granted` | an unknown grant, or a file grant outside `/work/` |
| `worker-draft-pending` | a sealed draft must be resolved first |
| `storage-unavailable` | the filesystem is not ready |
| `workspace-busy` | a sealed RAM workspace holds the read lease |

A program that reaches for an ungranted capability is refused by the
resident, not by its own bookkeeping: the call reports failure and the
resident logs `EIDOLON_LAUNCH_DENIED op=… capability=…`.

## Exit, accounting and receipts

`EIDOLON_LAUNCH_BEGIN` reports the path, `argc`, image pages, handle count
and generation. `EIDOLON_LAUNCH_END` reports the status, the end cause, the
generation and a receipt serial. The end causes are `exit` (the program's own
bounded status), `fault`, `timeout`, `out-of-memory` and `runtime-image`.

Every path — exit, fault, timeout, out-of-memory, an admission refusal and a
decoded processor fault — returns the image, stack, mailbox and page-table
frames to the resident baseline before the end line is printed, as #32's
lease rules require. `launch receipts` prints the bounded boot-local ring of
the last four receipts. A receipt is not durable: the boot-local ring is
empty after a cold restart, and a launch writes no filesystem record.

## Verify

```sh
make check-guest-launch
```

The host test builds its own fixture, so it needs neither a linker nor a
target compiler: it proves that the pinned-file frames equal the span load
page for page, that a refusal at the header, the table or either payload
changes no page table, and that the start-up record, its handle table and its
strings land inside the program's stack within the argument contract.

The Q35 gate runs on both 512-byte and 4 KiB NVMe namespaces:

- a valid program runs with its arguments and the default console-only grant,
  and an explicit `--grant` adds exactly the named authority;
- an ungranted clock, input, storage or file request is refused, and an
  ungranted file, an unknown grant and a grant outside `/work/` are refused by
  the controller;
- truncated, malformed and changed-after-check files are refused without
  being entered, and the rebind that proves the last case is a real new
  generation;
- exit, fault, timeout and an exhausted memory budget each return the full
  frame baseline, and no launch wrote to the filesystem;
- the same program runs again after a cold reboot, where the receipt ring is
  empty.

## Not claimed

No program starts another; no launch receives a directory, a writable file, a
namespace or shared memory; grants are boot-local and cannot be delegated;
the retry and reboot behaviour of a partially written program file is not a
new durability claim. Durable launch receipts, spawning, a native C library
and a POSIX personality remain separate work, in that order.
