# Lub and Eidolon: the convergence plan

[Lub integration contract](lub-design.md) · [Launch contract](native-launch-contract.md) · [Lub roadmap](https://github.com/Earnest-Williams/lub/blob/main/docs/roadmap.md) · [Lub x86-64 ABI](https://github.com/Earnest-Williams/lub/blob/main/docs/spec/abi-x86-64.md)

**Status: plan.** This is the one joint plan for the two repositories.
Lub's roadmap links here rather than keeping a copy. Steps J0 to J6
merged on 6 December 2026, J8 on 7 December 2026 (K9, #75) and J7 on
18 December 2026, as each step below records. Every step is done. Since
20 December the J7 and J8 gates pin Lub `42ba452`, which has L8's
pointers, arrays and function values and L9's floating point; J8 also
builds and runs a program using them inside Eidolon.

Both projects are heading for the same point: acceptance test 3a in the
[integration contract](lub-design.md#acceptance-tests-in-eidolon). A Lub
systems-tier program is built for the CPU Eidolon observes, sealed,
checked by the controller against reference results it holds, and
promoted only on success. This plan sets out the steps to get there in
dependency order. It also lists the tests both repositories share, so
that each side tests with the other in mind from the start, not only at
the end.

## Ground rules

1. **Neither repository waits for the other.** Every Eidolon step is
   worth doing in C without Lub. Every Lub step is worth doing on Linux
   without Eidolon. Lub is [active alongside Eidolon](lub-design.md)
   (7 December 2026, replacing the earlier deferral): Eidolon takes
   precedence, narrowly, and its features are still built first, in C.
2. **Pins, not live dependencies.** Eidolon makes
   [no compatibility commitments](current-verification.md#no-compatibility-commitments-yet),
   so its native ABI can change in any commit. Lub's Eidolon platform
   targets a named Eidolon revision, the *ABI pin*. Eidolon vendors Lub
   at a named Lub revision once it consumes Lub (test 1 onward). Moving
   either pin is a deliberate change that reruns the shared tests on
   both sides. Neither repository's CI follows the other's `main`.
3. **Fetch, don't copy, across the licence boundary.** Lub is MIT.
   Eidolon is all rights reserved. Lub's CI may fetch Eidolon's loader
   sources at the ABI pin to run the admission check (below), but Lub
   never commits Eidolon code. Shared test *data* is either generated
   independently on each side from a specification written here, or
   lives in Lub and is fetched by Eidolon at its Lub pin.
4. **The judge is never the candidate.** Eidolon's reference results for
   a component come from an oracle Eidolon owns, not from Lub's own test
   expectations. This follows
   [who declares a trial healthy](lub-design.md#who-declares-a-trial-healthy).

**ABI pin for J8:** Eidolon
`6f7091575fa6dc106eedeacb093b2652bdb664d3` (from memory stage M1
`258628651d418edbbb91edad9b7619c7bf8f0e7e`; J4 and J6 keep their own
older pins). Review the ABI diff in `guest/launch.h` (startup record,
capabilities and launch limits), `guest/guest_abi.h` (calls, mailbox and
stack), `shell/eid_ipc.h` (mailbox layout), `guest/runtime.c` (admission),
`guest/frame_pool.h` and `guest/runtime.h` (limits), and
`guest/build_handoff.h` (J5 handoff). Between the M1 and J8 pins the
launch header gained resident quota constants, and the frame-pool
index and empty-page-table recycling changed. The startup record, the
J5 calls and capability, mailbox, program-header admission and image
limits stayed the same. The M1 pin was the change that raised the
anonymous-memory launch cap from 40 to 504 MiB and allowed zero-filled
statics past the 4 MiB file image to fill the 512 MiB program range.

## The executable Eidolon admits

This section states what a Lub-emitted program must look like for
`run` to load it from `/work`. The rules come from `plan_image` and
`gu_rt_inspect_static_read` in `guest/runtime.c` at the ABI pin, with
`stored` set, which is the path `elf check` and `run` use. Each refusal
in the table is a whole-file refusal; there is no partial load and no
fallback.

**Checked.** A host build of that function was run against a conforming
three-segment ELF built to the recommended layout below, which it
admitted, and against ten single-field variants of it, each of which it
refused. The variants were: W+X text, program headers in a writable
segment, no `PT_GNU_STACK`, an executable stack, `ET_DYN`, 2 MiB
alignment, Linux OSABI, non-zero `e_flags`, an entry point in the data
segment, and a segment below the window. The `lub0` output for
`return 42` was also run through it and was refused. Behaviour at run
time (entry state, calls, exit) is taken from the source and was not
run on Q35 for this plan.

### File and header

| Field | Required value |
| --- | --- |
| File size | At most 4 MiB (`GU_RT_STATIC_ELF_FILE_MAX`) |
| `e_ident[0..7]` | `7f 45 4c 46 02 01 01 00`: ELF, 64-bit, little-endian, version 1, OSABI 0 (System V). GNU OSABI (3) is refused |
| `e_ident[8]` (ABI version) | 0 |
| `e_type` | 2 (`ET_EXEC`). No PIE, no `ET_DYN` |
| `e_machine` | 62 (x86-64) |
| `e_version` | 1 |
| `e_flags` | 0 |
| `e_ehsize` | 64 |
| `e_phentsize` | 56 |
| `e_phoff` | At least 64, a multiple of 8, table within the file |
| `e_phnum` | 1 to 32 |
| Section headers | Not read. They may be absent (`e_shoff = 0`, `e_shnum = 0`) or present for `gdb` |

### Program headers

Only two kinds are allowed in a stored program: `PT_LOAD` (1) and
`PT_GNU_STACK` (`0x6474e551`). Anything else is refused, including
`PT_NULL`, `PT_NOTE`, `PT_PHDR`, `PT_TLS`, `PT_DYNAMIC`, `PT_INTERP`,
`PT_GNU_RELRO` and `PT_GNU_PROPERTY`. GNU `ld` emits some of these by
default (notes, build IDs, properties), which matters if binutils is
ever used to build a test fixture.

Exactly one `PT_GNU_STACK`, with flags exactly `RW` (6), `p_filesz` 0
and `p_memsz` 0.

Each `PT_LOAD`:

- has the read flag (4); flags are at most 7; **never both write and
  execute**;
- has `p_memsz > 0` and `p_filesz <= p_memsz` (the difference is
  zero-filled, which is how statics and `.bss` work);
- has `p_align` exactly 4096, and `p_offset ≡ p_vaddr (mod 4096)`;
- starts in the image window `[0x60000000, 0x60400000)`, and its file
  bytes lie in it; zero-filled statics past them may run on to the end
  of the program range, `0x80000000`;
- shares no 4 KiB page with any other `PT_LOAD`, so every segment starts
  on a fresh page in memory;
- together with the others, has at most 1,024 pages that hold file
  bytes.

The program-header table must lie inside the file bytes of a
`PT_LOAD` that is **not writable**. The entry point must lie inside the
file bytes of an **executable** `PT_LOAD`.

Pages are mapped read-only unless the segment has W, and non-executable
unless it has X. A read-only segment with neither is a valid place for
headers and constants.

### Recommended layout

Use the same layout on Linux and Eidolon, so that Linux builds exercise
the shape Eidolon admits and the two platforms' outputs differ only in
their platform stubs:

| Segment | Flags | Virtual address | Contents |
| --- | --- | --- | --- |
| headers | R (4) | `0x60000000` | ELF header, program headers, string literals and other constants |
| text | R X (5) | next page | code, entry stub first |
| data | R W (6) | next page | statics; zero-initialized statics as `p_memsz` beyond `p_filesz` |
| stack | `PT_GNU_STACK` RW (6) | 0 | sizes 0 |

Four program headers, in that order. Each `PT_LOAD` has `p_offset`
equal to `p_vaddr - 0x60000000`, so the file is the image with every
segment padded to a page. Omit the data segment when a program has no
statics. Linux loads this layout without change: it is a static,
non-PIE executable at a fixed address.

Constants could also go in the text segment, as Eidolon's own
`guest/native_user.ld` does. Separating them keeps data out of
executable pages and costs one page.

Do not emit timestamps, build IDs, host paths or anything else that
depends on the build machine. Two builds from the same recorded inputs
must be byte-identical on both platforms.

### Platform limits

The layout rules above are the same on every platform. Sizes are not:
each platform supplies its limits to `lub1` as data, and the back end
does not change. On Eidolon, at the ABI pin:

| Limit | Value | Source |
| --- | --- | --- |
| Image window | `[0x60000000, 0x60400000)`, 4 MiB; every `PT_LOAD` starts in it and its file bytes lie in it | `GU_RT_IMAGE_MAX`, `plan_image` |
| Zero-filled statics | may run on to `0x80000000`; anonymous memory under the memory budget | `plan_image`, `static_pages` |
| Image pages holding file bytes, all `PT_LOAD`s together | 1,024 | `FP_NATIVE_IMAGE_FRAMES` |
| File size | 4 MiB | `GU_RT_STATIC_ELF_FILE_MAX` |
| Program headers | 32 | `plan_image` |
| Memory budget per launch | 1 MiB by default, at most 504 MiB; covers maps and statics | `GU_LAUNCH_MEMORY_*` |
| Anonymous memory that can be mapped | anywhere in `[0x60800000, 0x80000000)` not already mapped | `gu_rt_pages` |
| Arguments, capabilities | at most 8 arguments, 11 capabilities | `GU_ARG_COUNT_MAX`, `GU_LAUNCH_CAPS_MAX` |
| Run time | 2 s default and 60 s maximum at factory settings | `GU_LAUNCH_TIME_*` |

Since memory stage M1, zero-filled statics are anonymous memory charged
to the memory budget; only pages that hold file bytes count against the
window and the page limit. A program with large statics needs
`run --memory` at least that large. The S3 limit on static storage is
1 GiB (`bootstrap-subset.md`), and the frozen differential suite compiles
and runs a 1 GiB array. That still does not fit the 512 MiB program
range, so such a program cannot run on Eidolon until stage M2 or later.
Therefore:

- **Linux keeps the S3 limits.** The 1 GiB case compiles and runs on
  Linux, with the same segment shape and a large zero-filled data
  segment. `lub1` stays at full parity with `lub0`.
- **The Eidolon target refuses at compile time.** If a chunk's image
  would put file bytes past the window, or statics past the program
  range, `lub1` targeting Eidolon
  writes a named diagnostic, `lub1: platform limit exceeded at byte N`,
  exits with status 1 and emits no ELF. This follows the seed's existing
  "bootstrap limit exceeded" pattern. The diagnostic names the platform
  limit, so it is never mistaken for a language error.
- **Neither the seed nor the pin changes** to make room. The S3 limits
  are the language's; the window is Eidolon's.
- **Language limits come first.** A chunk over an S3 limit, such as the
  suite's "1 GiB + 1" array, gets the same diagnostic on both platforms.
  Only a chunk the language accepts can be refused for a platform limit.

### Entry state

- `%rip` is `e_entry`. All general registers are zero except `%rsp` and
  `%rdi`.
- `%rsp` and `%rdi` both hold the address of the `gu_startup` record
  (`guest/launch.h`): seven 64-bit fields, 56 bytes: `version` (1),
  `argc`, `argv`, `time_ms`, `memory_bytes`, `caps`, `ncaps`. The
  capability table (`{kind, handle}` pairs), `argv` pointers and argument
  text follow it on the stack.
- **`%rsp ≡ 8 (mod 16)` at entry.** The stack looks as if the entry point
  had just been called, but `[%rsp]` is the record's `version` field,
  not a return address. This is the opposite of Linux, where `_start`
  sees `%rsp ≡ 0 (mod 16)`. The entry stub must therefore adjust `%rsp`
  by 8 before calling `main`, and must **never return**: it ends with
  `GU_EXIT`.
- Check `version == 1`, `argc <= 8` and `ncaps <= 11`, and exit with a
  refusal status otherwise. Do not try to adapt.
- The stack is 1 MiB: `[0x100209000, 0x100309000)`, with the start-up
  block at the top. There is no guard page that Lub controls. Running
  below the bottom faults the worker. To keep Lub's own "stack exhausted"
  trap, the platform uses a fixed limit a little above `0x100209000`,
  instead of the `prlimit64` call `lub0` makes on Linux.

### Calls

Calls are `int $0x80`, with the operation in `%rax` and up to three
arguments in `%rdi`, `%rsi` and `%rdx`. The result comes back in `%rax`.
The `syscall` instruction is not a native call: a Linux system call
faults the worker, with no compatibility fallback. Treat every
caller-saved register as clobbered across a call. That is safe and costs
nothing that matters here.

Data passes through the main thread's **mailbox** at `0x100204000`
(`GU_MAIL`). Its request view is `ei_request` (`shell/eid_ipc.h`):
`n` is a `u32` at offset 4 and `bytes` starts at offset 88, at most
4,096 bytes (`EI_DATA`) per call.

The calls a Lub platform layer needs first, from `guest/guest_abi.h`:

| Call | `%rax` | Arguments | Result |
| --- | --- | --- | --- |
| `GU_OUTPUT` | 3 | bytes and `n` in the mailbox | **0 on success**, non-zero on refusal (no console grant, or over budget). This is the opposite sense from the other calls |
| `GU_EXIT` | 4 | `%rdi` = status, **0 to 255** | does not return. A status above 255 faults the worker |
| `GU_CAP_READ` | 11 | `%rdi` = file handle, `%rsi` = offset, `%rdx` = count (at most 4,096) | 1 with the bytes in the mailbox and their count in `n`; 0 on refusal. End of file is success with `n = 0` |
| `GU_CAP_WRITE` | 23 | `%rdi` = write handle, `%rsi` = offset, `%rdx` = 0 replace or 1 at-offset; bytes and `n` in the mailbox | 1, or 0 on refusal. Stages the launch's one proposed edit; the controller commits or discards it after a normal exit |
| `GU_VM_MAP` | 33 | `%rdi` = page-aligned address in `[0x60800000, 0x80000000)`, not already mapped, `%rsi` = length, a multiple of 4,096 and at most 2 MiB per call | non-zero on success; pages are RW, NX and zero. Counts against `memory_bytes` |

A handle comes from the capability table: find the entry whose `kind`
is `GU_CAP_FILE_READ` (16) or `GU_CAP_FILE_WRITE` (256). Console output
is `GU_CAP_CONSOLE` (1) and is granted by default.

### Mapping the bootstrap subset onto Eidolon

S3 programs use three Linux calls. Lub's Eidolon platform layer maps
them so that the whole S3 corpus runs unchanged:

| S3 call | Eidolon platform layer |
| --- | --- |
| `sys_write(1 or 2, view)` | `GU_OUTPUT` in chunks of at most 4,096 bytes; returns the byte count, or `-1` on refusal. Any other descriptor returns `-1` |
| `sys_read(0, view)` | `GU_CAP_READ` on the first file-read grant, with the offset kept by the platform layer; returns the byte count, `0` at end of file, `-1` with no grant. Any other descriptor returns `-1` |
| `sys_exit(status)` and `main`'s result | `GU_EXIT` with `status & 255`, which matches Linux's low byte |
| a trap | `GU_OUTPUT` with the same one-line report, then `GU_EXIT` 134; a refused output does not change the status |

Standard output and standard error both reach the console, in the order
written. A test that compares output on Eidolon therefore needs the
expected writes to both descriptors as one ordered stream (see J4).

## Steps, in dependency order

Each step names who does it and what makes it done. "Both" means each
repository has a part.

**J0. The admission check, shared (both).** *Merged 6 December 2026 (Lub #22, Eidolon #56).*
Eidolon: a host tool, `elf-admit FILE`, built from `guest/runtime.c` the
way `check_native_loader` is, prints the `gu_static_elf_info` or the
refusal. Commit the conforming fixture and the ten refusal variants from
this plan as a test. Lub: a CI step that fetches Eidolon at the ABI pin,
builds `elf-admit`, and runs it on every ELF the Lub tests produce for
the Eidolon layout. *Done when* both CIs run it and a deliberately bad
layout fails Lub's CI.

**J1. `lub1` at S3 parity on Linux (Lub).** *Merged 6 December 2026 (Lub #23).*
`lub1` is written in S3 and compiles S3. It emits the recommended layout
from its first output. It passes the existing 388 hand-written cases and
the generated and mutated programs against `lub0_model.py`, exactly as
`lub0` does: acceptance, diagnostics, exit status, output and trap
reports. *Done when* the differential suite passes for `lub1`, and every
`lub1` Linux output that fits Eidolon's [platform
limits](#platform-limits) passes J0. Outputs over those limits (the 1 GiB
cases) are exempt from J0 only. CI reports how many were exempted, so the
exemption cannot grow unnoticed, and checks that each exempt output has
the recommended segment order and flags. If S3 is too small to write
`lub1`, amend S3 in `bootstrap-subset.md` first, as that specification
already allows.

**J2. The Eidolon platform layer for S3 (Lub).** *Merged 6 December 2026 (Lub #24).*
An entry stub and the four mappings above, selected by a target option.
The back end does not change. Lub's roadmap allows target support before
P2a. The target supplies Eidolon's [platform limits](#platform-limits).
*Done when* every S3 program in the corpus either builds for Eidolon,
passes J0 and contains no `syscall` instruction (check with an
independent disassembler), or is over a platform limit and gets the
"platform limit exceeded" diagnostic with no ELF. A program Linux
accepts may not be refused on Eidolon for any other reason.

**J3. A batch runner for stored programs (Eidolon).** *Merged 6 December 2026 (Eidolon #57).*
A Q35 test that stores a list of ELFs and input files in `/work`, runs
each with `run` and a file grant for its input, and returns per program:
the console text, the exit status and the receipt's end reason (exit,
fault, timeout, out of memory). It is useful for any C-built stored
program, and is the harness every later step reuses. *Done when* it runs
a set of C-built programs, including ones that fault and time out, and
reports each correctly.

**J4. The S3 corpus on Eidolon (both).** *Merged 6 December 2026 (Eidolon #59).*
J2's builds of the corpus go through J3. Expected results come from
`lub0_model.py` at Eidolon's Lub pin. The model records writes to both
descriptors as one ordered stream for this comparison, and runs with
Eidolon's [platform limits](#platform-limits): for a case over them,
such as the 1 GiB arrays, the expected Eidolon result is the compile-time
refusal, not a run. Those cases test that the limit is enforced; they are
not gaps in conformance. *Done when* every case matches. This is the platform conformance test: the same programs,
the same oracle, two platforms.

**J5. The build handoff with a C compiler (Eidolon).** *Merged 6 December 2026 (Eidolon #58).*
[Acceptance test 2](lub-design.md#the-build-job-and-handoff): a build job
seals an artifact and manifest, the controller checks the digest and
admission (J0's rules, in the resident), runs the exact bytes for trial
against reference vectors it holds, and moves the component's binding
only on success. The first candidate is a C-built XOR program reading
the vectors below. A deliberate wrong candidate (OR in place of XOR, as
in [M24](history/native-xor-m24.md)) is rejected, and a missing result counts as
a failure. *Done when* both the right and wrong candidates behave as
stated and the confirmed version still runs after a rejection.

**J6. M1 on Linux, with the Eidolon layout kept (Lub).** *Merged 6 December 2026 (Lub #25, Eidolon #60).*
`lub1` grows the M1 features: fixed-layout structs, checked results,
DWARF line tables and call-frame information, and reproducible builds.
The M1 program is also built for Eidolon and passes J0 and J3. *Done
when* Lub's M1 exit criteria pass and the Eidolon build runs through J3.

**J7. The XOR component in Lub (both).**
The systems tier expresses AVX2 through typed target intrinsics, as
decided in Lub's
[decision 0002](https://github.com/Earnest-Williams/lub/blob/main/docs/decisions/0002-target-intrinsics.md):
`x86_64.avx2.loadu`, `xor` and `storeu` over an opaque, local-only
`v256`, bounds-checked through views and gated at compile time by the
build's hardware profile. No vector crosses a function boundary or stays
live across a call, so this step defines no vector ABI. The scalar and
AVX2 variants are separate builds, each under its own hardware profile.
Until staging (P3) can choose a path at build time, they may be two small
source files sharing the same I/O code. The job builds only the variant
for the CPU Eidolon observed; there is no run-time CPUID dispatch. Lub
implements those intrinsics and the decision's tests, then writes both
variants and checks them against the vectors on Linux. A build that
uses the intrinsics under a profile without AVX2 fails at compile time,
so a job given the wrong profile never seals an artifact, and the
controller keeps the confirmed version. Test that case too. Eidolon runs them through J5 in place of the C candidate. *Done
when* this is acceptance test 3a with the compiler run outside Eidolon:
both Q35 CPU profiles select, validate and promote the right variant,
and a wrong one is rejected.

*Done in Eidolon L7 with Lub #32.* L7 turned on XSAVE (with AVX in
`XCR0`) on every core and saves it per thread. Lub's Eidolon platform
now sends standard output to a granted file, which is how a trial
candidate returns its result. `tests/check_guest_j7_handoff.py` (the
`l7-machine` workflow, pinned to that Lub revision) builds the scalar
and AVX2 compilers and both variants on Linux, checks that the scalar
compiler refuses the AVX2 source, and on each CPU profile selects from
the `avx2=` bit Eidolon reports: Haswell promotes the AVX2 variant;
IvyBridge first refuses the AVX2 variant (it faults with `#UD`, nothing
becomes active) and then promotes the scalar one, on both sector sizes.

**J8. The compiler inside Eidolon (both).**
The J8 build gate runs a stored Lub compiler on Q35 with the J5 grants:
the source as the first file and the declared trial input as the
second. Lub computes the three manifest digests independently of the
resident. The controller checks them and compares the exact sealed
artifact with the Linux-hosted compiler's reference byte for byte.
It repeats from a cold boot, checking both NVMe sector sizes. The
sealed artifact must pass loader admission and a fixed-layout struct
and checked read-through-EOF smoke test. A mismatched reference or
trial input is tested, and the proof commands never publish a binding.

The same cold boots also build `tests/fixtures/lub_l9_smoke.lub` with
the stored compiler, compare it byte for byte with the Linux build and
run it from the seal. It reads the trial input through its grant, keeps
a `u64`-keyed table of records reached through pointers, folds it
through a table of function values in `f64`, and checks `//`, `%` (x87
`fprem`) and an `f32` division against bit patterns computed in Python.

This gate replaces the M1 console-rendered comparison. It proves the
compiler and handoff part of [acceptance tests 1 and 3a](lub-design.md#acceptance-tests-in-eidolon).
The two-profile Lub XOR build, independent XOR trial, and promotion
remain the J7 integration step; the J8 smoke is not a substitute for
them. J5's C candidate promotion and rejection gate still runs.

## Shared tests

| Test | Lives in | Used by | Step |
| --- | --- | --- | --- |
| Admission check and its fixture corpus | Eidolon (`elf-admit`, fixtures) | Lub CI, fetched at the ABI pin | J0 |
| S3 corpus and `lub0_model.py` | Lub | Eidolon, fetched at its Lub pin | J1, J4 |
| Platform conformance: the same S3 programs, same oracle, Linux and Eidolon | Lub corpus, Eidolon runner | both | J4 |
| XOR reference vectors | Specified here; each side generates its own | Lub's Linux tests; Eidolon's controller | J5, J7 |
| Wrong-candidate builds | Eidolon (C first), then Lub | Eidolon's controller | J5, J7 |
| Reproducibility: same inputs, same bytes | both | both | J1, J6, J8 |

### XOR reference vectors

Each side generates the vectors independently from this specification
and computes the expected results with its own scalar oracle. Record
the SHA-256 of the generated input file here once the first generator
lands; both generators must then match it.

- Operands are 64 bytes. Each case gives two inputs, `a` and `b`, and a
  destination.
- Input bytes come from xorshift64* with state `x = 0x4c75624569646f6e`.
  Each step is `x ^= x >> 12; x ^= x << 25; x ^= x >> 27`, then the
  output is `(x * 0x2545f4914f6cdd1d) mod 2^64`, and the byte used is its
  top byte (`output >> 56`). Bytes are drawn case by case, all of `a`
  and then all of `b`.
- Cases 0 to 8: `a`, `b` and the destination each start `k` bytes past
  their 16-byte leading canary in distinct 16-byte-aligned buffers, for
  `k` = 0 to 8 (unaligned access). Case 9: the destination is the exact
  same address as `a`, at alignment offset 1; `b` has offset 0. Case 10:
  the destination is the exact same address as `b`, at alignment offset
  5; `a` has offset 0. Neither is a shifted overlap.
- The canonical input file is the eight ASCII bytes `EIDXOR01` followed
  by eleven records of 128 bytes each: 64 bytes for `a`, then 64 bytes
  for `b`. There are no additional fields or padding; offsets and
  aliasing are implied by the case index. Its 1,416 bytes have SHA-256
  `f8ab458d6d662c1a29a43c51d2db74e94b04cbd28ff6c59e77c0e1eda4c2578d`.
- Each destination has 16 bytes of `0xa5` immediately before and after
  its 64 bytes. The result is eleven records of 96 bytes, each the
  actual leading canary, destination bytes, and trailing canary from
  that case. No header or padding. A result is wrong if any canary
  changes.
- The program reads the inputs via its file grant and stages exactly one
  1,056-byte replacement at offset zero through its result write grant.
  No result file is published. The controller compares every byte with
  its own results, including the canaries. A successful exit cannot
  stand in for a result.

### J5 C build handoff interface

The `guest-build-handoff` profile runs
`handoff build /work/BUILDER.elf /work/SOURCE /work/INPUT`. The two
paths are pinned file views at the same committed generation, granted
only for reading. A single foreground worker gets 4,000 ms and 1 MiB
of anonymous memory, and an append-only private artifact workspace of
at most 4 MiB. There are no grants for console, ambient storage,
spawning, threads or publication. The C test compiles candidate bytes
with Clang on the host. A stored native build job streams those bytes
into the workspace and seals the output with its input hashes and log.
This proves the handoff with a C-built component, not a C compiler
running inside Eidolon.

Only this build profile adds the `GU_CAP_HANDOFF` grant (kind 512) and
the `GU_HANDOFF_APPEND` and `GU_HANDOFF_SEAL` calls (24 and 25). Both
use `%rdi` for the workspace handle, `%rsi` for the current byte count
and `%rdx` set to zero; success is 1. Append copies 1–4,096 bytes from
the mailbox at exactly the current end. Seal takes a manifest from the
mailbox: 32 raw SHA-256 bytes of the artifact, two 32-byte input digests
in grant order, then 1–256 bytes of printable ASCII, tab or newline
build log. Seal freezes both artifact and manifest; later appends and
seals are refused. Only a normal zero exit retains a sealed workspace.
J8 targets these calls at the reviewed pin above without changing their
numbers or wire format.

`handoff trial` checks the claimed hashes against resident-computed
ones, admits and launches the exact sealed bytes, then checks the
staged result. Trial authority is limited to the read-only vectors
and a private result sink; neither sandbox can write the active name.

Only the controller can atomically move the binding at
`/system/xor-component` and record `/system/xor-build-manifest` in the
same EFS generation. It streams the artifact into unreferenced blocks
to avoid the routine RAM-draft size limit. `handoff status` reports the
confirmed digest; `handoff run` reads, rechecks and runs the confirmed
artifact after a completed attempt. `handoff discard` drops a pending
workspace without publication. A lost acknowledgement is reported as
unknown, not as a definite rejection.

The `J5 Build handoff` workflow uses Q35 TCG and both 512-byte and
4 KiB NVMe sectors. It checks correct XOR promotion (including an
artifact above 256 KiB), wrong and missing results, digest and
admission refusals, canaries, and confirmed execution after rejection
and after a cold boot. It does not test physical hardware.

### J8 compiler build and byte check

`handoff build --compiler /work/LUB1.elf /work/SOURCE /work/INPUT` uses
the same grants and seal as J5, with [operator limits](workbench.md#operator-limits).
Factory settings provide a 60,000 ms deadline and the ELF's zero-filled
static pages plus 64 MiB of workspace. The ordinary J5 build and trial
request 4,000 ms and 1 MiB subject to the same launch maxima. The artifact workspace still
accepts at most 4 MiB and retains only a sealed zero exit.

`handoff compare /work/REFERENCE.elf` verifies the seal and compares
every byte through a pinned, read-only reference view. It does not
turn matching SHA-256 text into evidence of byte equality.
`handoff run-sealed` verifies the seal, admits and executes the
exact artifact with only the second declared input, from the
original committed generation. It never promotes, and the console
operator still discards the seal explicitly. A successful exit here
is not interchangeable with a validated XOR result.

## Hints

- **Build the layout first, the code second.** Getting `lub1`'s first
  "return 42" through J0 on day one is cheaper than retrofitting a
  segment layout under a working compiler.
- **Keep the platform layer to stubs.** The entry stub and the three call
  mappings are the only code that should differ between Linux and
  Eidolon builds. If a difference appears anywhere else, the back end
  has learned about a platform, which the Lub design forbids.
- **Do not trust Linux to catch layout mistakes.** Linux happily loads
  W+X segments, writable program headers and missing `PT_GNU_STACK`.
  Only J0 catches these.
- **Mind the two inverted conventions.** `GU_OUTPUT` returns 0 for
  success, and the entry stack is off by 8 from Linux. Both fail quietly
  rather than loudly.
- **Mask the exit status.** `main` returns an `i32`; Eidolon faults
  above 255. `status & 255` keeps Linux's meaning.
- **One ordered output stream.** On Eidolon, a program's standard output
  and its trap report share the console. Tests that check them
  separately on Linux need an ordered combined form for Eidolon.
- **Budgets are part of the result.** A launch has a time budget
  (factory default 2 s, factory maximum 60 s) and a memory budget (default 1 MiB of
  memory, at most 504 MiB). A test that times out on Q35 under
  emulation may pass natively, so J3 records the end reason, and J4
  sets explicit budgets rather than relying on the defaults.
- **Watch the pin, not `main`.** When Eidolon changes a call number or a
  launch limit, Lub notices at the next pin bump, from the diff of the
  four files named above. That is the intended moment to adapt.
