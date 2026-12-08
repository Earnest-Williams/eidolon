# M38: The Eidolon Luau shell, on Linux

`eid` is an interpreter-first CLI backed by real EidolonFS images. One
Luau environment supports an interactive one-line REPL, inline commands,
and source scripts. It can store a script
on the filesystem and run it from a fresh process. This is not an EFI or
guest runtime yet; QEMU tests that the **actual image written by the
shell** cold-mounts through the guest's native NVMe driver.

## Build a local copy

The build pins the [Luau 0.748 upstream release](https://github.com/luau-lang/luau/releases/tag/0.748)
(commit starting `3d91c9d`). The delivery includes the unmodified source
archive and upstream licenses. To build on Linux with GNU Make, C/C++
compilers and Python 3:

```sh
sha256sum -c vendor/SHA256SUMS
mkdir -p ../.eidolon-toolchain/luau-0.748
tar -xf vendor/luau-0.748.tar.gz --strip-components=1 \
  -C ../.eidolon-toolchain/luau-0.748
make -j8 OUT=build-m38 check-eid
```

If building from a checkout without the bundled archive, download the
[exact source archive](https://codeload.github.com/luau-lang/luau/tar.gz/refs/tags/0.748)
and check the same hash before unpacking. An existing matching source
tree can also be passed with `LUAU_DIR=/path/to/luau-0.748`. Only the
upstream compiler, AST, bytecode, VM and common libraries are built.
No JIT, no off-host service, and no LuaJIT comparison in this milestone.
The host uses Linux `close_range` (Linux 5.9+; glibc 2.34+ wrapper).

## Try it on a disposable image

```sh
python3 tools/mkefs.py scratch.raw --dir /work
build-m38/host/eid --image scratch.raw --commit run examples/shell/install-answer.luau
build-m38/host/eid --image scratch.raw --commit runfs answer.luau
build-m38/host/eid --image scratch.raw -e 'fs.stat("result")'
build-m38/host/eid --image scratch.raw
```

The second command publishes `/work/answer.luau`; the third loads its
source from that image and publishes `/work/result`. Leave off
`--commit` to preview: the worker still sees its draft changes but the
controller opened the image read-only and discards the draft at exit.
The REPL accepts `:help`, `:quit`, statements, and expressions; use
`run FILE` for multiline source or `runfs PATH` for multiline stored
source. Locals are ordinary chunk locals; REPL globals survive between
lines in the session. The renderer shows a bounded preview of tables.

| API | Behavior |
| --- | --- |
| `fs.begin()` | Open the session's single writable RAM draft. |
| `fs.read(path [, offset [, maxBytes]])` | Read up to 4 KiB by default; returns binary-safe string, empty at EOF. |
| `fs.stat(path)` | Return a table with `kind` and exact numeric `size` (EFS sizes fit in 53 bits). |
| `fs.mkdir(path)` | Create a directory inside the draft; the parent must exist. |
| `fs.write(path, bytes)` | Create or replace an entire file with up to 4 KiB of bytes. |
| `fs.seal()` / `fs.discard()` | Freeze the draft for the controller, or drop it. Sealing never publishes. |
| `fs.generation()` | Exact decimal string for the currently published generation, without floating-point rounding. |

Paths are relative to `--scope` (default `/work`), or absolute but still
within it. There is no host working-directory traversal, external command
execution, general POSIX compatibility, mount API, or live streaming
binding. Errors are readable symbols such as `DENIED` and `MISSING`,
with Luau source locations.

## Authority and bounded execution

- A forked worker owns the compiler and VM, with no raw volume descriptor.
  Its only filesystem interface inside the language is a short,
  enumerated IPC request list. The controller performs every operation
  using owner-scoped EFS transaction, version and object handles; none of
  the tokens are exposed as Luau numbers. Direct-to-disk staging is not
  granted to the worker. The filesystem source reader reads only
  published versions at script start.
- Publication requires all three conditions: the caller passed
  `--commit`, the worker sealed its draft, and the worker exited
  successfully. An uncaught error on **any** line of a REPL session
  prevents that session from publishing. A deliberate caught error
  stays under script control. The checked object set does not change
  after seal. Failed, unsealed and default-preview runs leave the image
  byte-for-byte unchanged under the supported test profiles.
- This uses Luau's [embedding sandbox APIs](https://luau.org/sandbox/),
  a fresh VM per worker, a read-only builtin environment, and no OS,
  debugger, module-loading, native JIT, raw bytecode loader, or
  shell-evaluation functions in the language environment. The compiler
  accepts at most 64 KiB of NUL-free source and only its own output is
  loaded. The VM has a 32 MiB allocation budget; workers also have OS
  resource limits, a bounded output/request budget and an evaluation
  deadline. Noninteractive sessions additionally have a supervisor
  deadline. Output escapes raw control/non-ASCII bytes (other than
  ASCII newline and tab).
- This is a host prototype, not a general security boundary against
  native-code compromise: the worker runs under the same OS user and
  this version has no syscall sandbox. Use it on disposable images.
  Guest userspace/process isolation, native port, richer REPL, installed
  packages, bulk I/O, and external command invocation are out of scope.

## Verification

`make OUT=build-m38 check-eid` runs real executable tests, including
scoping, RAM preview, unsealed and sealed-but-failing scripts, timeout,
output and memory limits, killed process group, fresh REPL and independent
on-disk export. With QEMU and matched OVMF code/vars, run
`make OUT=build-m38 check-eid-qemu`: it also cold-mounts the shell's output
via emulated NVMe at 512-byte and 4 KiB logical sectors and verifies that
both the stored source and the resulting file match exactly, with no
guest storage writes. The guest verifies file bytes, not Luau execution.
