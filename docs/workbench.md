# A usable Eidolon and Lub: the barriers

23 December 2026. Earnest wants a system he can boot, interact with,
write Lub programs in and use for persistent work, so that its gaps show
up in use rather than in synthetic tests. This document lists what stands
between today's images and that, and separates what blocks practical use
from what is an eventual architectural improvement. It proposes one
image and one host launcher as the deliverable.

Facts are from the code and docs at `main` on this date; where a claim
is reasoned rather than tested, it says so.

## Using it (W1 and W2, 24 December 2026)

```sh
python3 tools/workbench.py init --lub ../lub     # once: image, lub1, a 256 MiB volume
python3 tools/workbench.py import prog.lub       # into /work/src/
python3 tools/workbench.py build /work/src/prog.lub prog
python3 tools/workbench.py run prog              # on a later boot
python3 tools/workbench.py boot                  # the console yourself; Ctrl-A X powers off
python3 tools/workbench.py ls
python3 tools/workbench.py export /work/bin/prog.elf prog.elf
```

State is in `~/.eidolon/workbench` (`--state` to change it). Each command
but `init`, `ls` and `export` boots Eidolon once, KVM where `/dev/kvm` is
usable and TCG otherwise, does its work at the console, and powers off;
the volume is backed up to `volume.raw.bak` first. The U6 elapsed-time check alone
runs for at least 70 guest seconds.

- **Import** uses a new console command, `put begin /work/PATH SIZE`,
  `put data HEX`, `put end SHA256`: bytes are checked against size and
  digest and published in one generation (at most 1 MiB a file).
- **Build** runs `lub1` inside Eidolon (`handoff build --compiler`), then
  `handoff keep /work/bin/NAME.elf`, which publishes the sealed artifact
  and `NAME.elf.manifest` (artifact and input digests) in one generation.
  A refused build shows `lub1`'s diagnostic, which now reaches the console
  (Lub #43; Eidolon grants the console to compiler builds), with the line
  and column the tool works out from the byte offset.
- **Export** wraps `inspect_efs.evaluate()` and `inspect_efs.export()`.
- **Gate**: `make check-workbench` (`tests/check_workbench.py`), workflow
  `workbench.yml` under TCG and KVM: import, a refused build, build and
  keep, run on a later boot, list, and export, whose bytes must equal the
  Linux-hosted `lub1`'s output for the same source. The gate also exercises
  policy changes across boots, rejected transactions, a one-build override,
  a managed run beyond 70 seconds and the original admission receipt.

**The image (U1, 25 December 2026)** is `guest-workbench`: the SMP broker
kernel of `guest-native-smp-probe` (application processors, background
jobs, core pools, the `eid` Luau REPL at `luau>`, staged writes and
`commit`) with the build handoff (`handoff`, `put`) compiled in. A
compiler build gets its zero-filled statics plus 64 MiB by default as its memory
budget: P2's `lub1` (Lub `7f0d700`) has about 200 MiB of statics, more
than the old fixed 192 MiB, and could not run in Eidolon before.
`EIDOLON_WORKBENCH_IMAGE` selects another image.

**Program I/O (U5, 28 December 2026).** Rebuild the workbench compiler
with Lub `e496e19` or later and rebuild programs to get the new stubs.
Each `--grant` supplies one pinned input in order (fd 0, 3, 4, 5).
Repeated grants of the same file have independent cursors.

`--directory /work/src` grants a listing on fd 6. Each `sys_read` needs
a 96-byte view or larger and returns one direct child in path order.
The little-endian record holds generation and size (u64 at 0 and 8),
kind (u32 at 16, 1 file or 2 directory), name length (u32 at 20) and
up to 72 name bytes at 24. A short nonempty view or absent grant
returns -1. Zero from the kernel means end or refusal. Restart on a
generation change. Listing grants no file contents to the Lub reader.

`--output` creates the destination if absent and grants one proposed
replacement. The first `sys_write(1)` replaces, later calls append.
Use fd 2 for diagnostics. A foreground launch takes its limit from
`launch.draft_bytes` at admission (default 1 MiB, range 4 KiB to 4 MiB).
For example, enter `set launch.draft_bytes 2097152` at the console
before a 2 MiB run. A refused mailbox write leaves the accepted prefix
intact. Check the return value and exit nonzero on incomplete output.
The launcher only commits a successful run. A manual console operator
can inspect a draft after any normal exit.

```
python3 tools/workbench.py --state ~/eidolon-work run io \
    --grant /work/src/a.txt --grant /work/src/b.txt \
    --grant /work/src/b.txt --grant /work/src/a.txt \
    --directory /work/src --output /work/out/io.txt
```

The foreground workspace holds the draft until approval. Above 248 KiB
the controller streams to a contiguous free extent by file identity.
The data and receipt publish together. Insufficient contiguous space
can still prevent commit. Background jobs cannot hold this workspace.

## Editing files in the guest (W4)

The native Luau shell includes a line editor implemented in Luau. There is
no host-side editor, import or package installation needed. From the
controller enter `eid`, then `:edit PATH` (relative paths are under `/work`).
It opens existing text or a new, empty buffer for a missing file. The editor
works with Lub, Luau and other text; it does not execute the text.

```text
eidolon> eid
luau> :edit src/hello.luau
edit> a 0
text> print("hello")
text> .
edit> p 1
1  print("hello")
edit> w
Editor draft sealed; :run to try it, :commit to publish
luau> :run src/hello.luau
hello
luau> :commit
```

Answer the controller's publication prompt. `w` never publishes directly.
Until publication, `:run` sees the sealed draft; a cold boot sees only
committed bytes. Publish with `:commit` rather than `:quit` followed by
`commit ID`: if any source has failed in this shell, `:quit` ends it with
an error and the controller drops its draft.

If the program is wrong, `:edit` the file again and `w` again; there is no
need to publish or discard in between. Other files can be added to the same
draft, up to eight files and 240 KiB together (a fuller one could be
sealed but not published). A sealed draft cannot be written, so `w` reads the
editor's earlier draft, discards it and seals a new one with the same files
and the new text. If that fails it puts the earlier draft back, and says so
if it cannot; the buffer is kept either way.

`:edit` refuses to open when a draft made any other way (`:paste`,
`fs.begin`) is present, and never changes or discards it. It also refuses a
new file in a folder that does not exist; make and publish the folder first
(`fs.begin(); fs.mkdir("NAME"); fs.seal()`, then `:commit`). An unchanged
existing file is not saved again. A new empty file can be sealed
with `w`. The editor rechecks the original bytes and refuses a stale save.

| Command | Effect |
| --- | --- |
| `p [FIRST [LAST]]` | Print numbered lines; default is current line, at most 20 at once. |
| `a [LINE]` | Insert after LINE; `a 0` inserts at the start. In an empty file `a` is enough. |
| `c [FIRST [LAST]]` | Replace inclusive range. |
| `d [FIRST [LAST]]` | Delete inclusive range. |
| `eol` | Toggle final LF (a final blank line must be deleted before removing its LF). |
| `s` | Show line count, bytes, cursor, modification and final-LF state. |
| `w` | Seal and return to Luau, or refuse and keep the buffer. |
| `q` / `q!` | Quit unchanged / abandon edits. |
| `?` | Help. |

During `a` or `c`, enter one line at a time; `.` completes the edit and
`:cancel` cancels it. Prefix a literal leading `.` or `:` with another
of the same character. A refused input invalidates the entire insertion.
Existing bytes (including tabs, CRLF and non-ASCII bytes) are retained on
unmodified lines; inserted lines use LF separators. The console displays
non-printable bytes as hex escapes and previews the first 512 bytes of
long lines. Input uses the existing 255-byte ASCII console line interface
(indentation tabs where enabled); a file is limited by the shell's current
64 KiB source bound and must not contain NUL. For bulk edits or longer
lines, host import remains available. These are current frontend limits,
not a file format or a future editor architecture limit.

The document model, session commands and file adapter in
[`shell/editor.luau`](../shell/editor.luau) are separate from the thin native
shell bridge. A future pane or graphical view can reuse the document and
supply its own input/display and storage adapter. No new storage authority
or kernel filesystem interface was added. `make check-editor-model` tests
the module using the pinned Luau runtime, independently of QEMU. The
workbench gate tests actual ring-3 editing, draft isolation, cancellation,
controller commit and cold exported bytes under TCG and KVM.

## Operator limits

On the guest controller, inspect the active policy with `limits show`.
Use `limits set KEY VALUE [KEY VALUE ...]` to change it for this boot.
Use `limits save` to publish the complete active policy to
`/system/launch-limits`. A failed save leaves the active values in RAM
and the committed policy unchanged. Retry after clearing the storage
fence or pending draft. A missing file selects factory settings. An
unreadable or invalid file blocks new launches and handoffs until the
operator restores the volume. This store is independent of `settings reset`.

| Key | Factory value | Applies to |
| --- | ---: | --- |
| `launch.time.default` | 2 s | Guest run without an explicit time |
| `launch.time.maximum` | 60 s | Finite launches, children and handoffs |
| `launch.memory.default` | 1 MiB | Guest run without explicit memory |
| `launch.memory.maximum` | 504 MiB | Anonymous memory including statics |
| `compiler.time` | 60 s | Compiler handoff |
| `compiler.workspace` | 64 MiB | Space added to the compiler's page-rounded statics |
| `replay.time.maximum` | 60 s | Independent execution allowance for replay |

The controller accepts positive whole milliseconds or `ms`, `s`, `m`, `h`
suffixes, and positive page-aligned byte counts or `KiB`, `MiB` suffixes.
Output uses milliseconds and bytes. Time must fit a 64-bit nanosecond
interval and a deadline measured from admission. Memory cannot exceed
the 504 MiB address window. Defaults, compiler time and workspace must fit
their respective maxima. The full compiler allocation must also fit when
the ELF is admitted. No budget reserves physical frames in advance.

A single set validates all pairs together. Duplicate keys, overflow or
inconsistent values reject the whole change. To reduce the maximum below
the compiler deadline, change both in one command. For example,

```text
limits set launch.time.maximum 10s compiler.time 10s
limits save
```

The workbench boots once per command, so its `limits set` also saves.
For example, to allow a longer build and run,

```sh
python3 tools/workbench.py limits show
python3 tools/workbench.py limits set launch.time.maximum 6h compiler.time 20m compiler.workspace 128MiB
python3 tools/workbench.py build /work/src/hello.lub hello --time 15m
python3 tools/workbench.py run hello --time 2h
```

A build override lasts one boot. Without an override, build uses
`compiler.time` and workbench run requests the active launch maximum.
The host waits for the selected duration plus 25 seconds for the reply.
Guest `run --time` still takes milliseconds. Use `start --resident` for
a renewable CPU allowance. Zero does not disable a finite deadline.

Changes apply to new admissions, including restarts and child spawns.
Running jobs retain their budgets. Children must also fit their parent's
remaining CPU, deadline and memory grant. A child wait is bounded by the
caller's deadline. Workers can read their own startup budgets and cannot
edit policy. Replay presents the recorded budgets to the program.
`launch receipts` shows the admission revision and requested and
admitted milliseconds and bytes. Admission is exact, with no silent
reduction. Revisions increment on successful sets and resume from the
saved value on reboot. Unsaved revisions are local to the boot.

## What existed on 23 December 2026

This is the starting point the barriers below were judged against. The
current image is `guest-workbench`, described [above](#using-it-w1-and-w2-24-december-2026).

- **`guest-native-source`**, the reference image: boots on Q35 under
  TCG, gives the `eidolon>` console, the `eid` Luau REPL in ring 3,
  `:run` of stored Luau source, staged writes under `/work` that the
  controller commits with receipts, and `run` of stored static ELFs.
- **`guest-native-smp-probe`**: adds launches on application
  processors, background jobs and core pools.
- **`guest-model-resident`**: adds the host model link, durable
  conversations, restore points and the host inbox.
- **`guest-build-handoff`**: runs `lub1` inside Eidolon
  (`handoff build --compiler /work/lub1.elf SRC INPUT`), seals its
  output, and can `handoff run-sealed` or `handoff compare` it.
- **Lub**: `lub0` (the seed) and `lub1`, which compiles the M1 systems
  tier (integers, floats, pointers, arrays, records, error unions,
  `defer`) for Linux and Eidolon. No VM, ordinary tier, staging or shell.

Every piece needed for "write Lub, build it, run it, keep it" existed in
some image. No image had them together, and the joins between them were
missing.

## Barriers that prevent practical use

Ordered by what a first real session would hit.

| # | Barrier | Effect | Smallest fix |
| --- | --- | --- | --- |
| U1 | **Done (25 December): `guest-workbench`.** Before: **no single image.** The shell with persistent `/work`, background jobs, and in-guest `lub1` builds live in different images; `guest-build-handoff` is not built on the multiprocessor launch path. | A session cannot write, build and run in one boot. | A `guest-workbench` image: `guest-native-smp-probe` plus `EIDOLON_BUILD_HANDOFF`. |
| U2 | **Done (W2): `handoff keep`.** Before: **a built program cannot be kept.** `handoff build --compiler` produces a sealed artifact that can be compared or run once (`run-sealed`); only the fixed XOR component can be promoted. | Every run recompiles; no program accumulates. | `handoff keep /work/NAME.elf`: the controller publishes the sealed artifact under a name the operator gives, in one generation with its manifest (the J5 promotion path, generalised from `/system/xor-component`). |
| U3 | **Done for host files (W1): `workbench.py import` over `put`.** Before: **no way to get text in except by typing Luau strings.** No editor; files enter at image build (`mkefs`) or through `fs.write` in the REPL. | Writing a 200-line Lub program is impractical. | Host import: the launcher copies a host directory into `/work/src` as a staged draft at boot, which the operator commits. In-guest editing is now available (above). |
| U4 | **Done offline (W1): `workbench.py export`.** Before: **export is not wired into a workflow.** Offline export already works: `tools/inspect_efs.py VOLUME --extract /work/PATH --output FILE` (since [M35](history/eidolonfs-m35.md)) selects the newest valid committed generation, or one named with `--generation`, checks `--uuid`, handles sparse and multi-extent files, streams, opens the volume read-only and refuses to overwrite its output. `check_efs.py`, `check_efs_trees.py`, `check_guest_luau.py`, `check_efs_namespace.py` and `check_efs_recover.py` use it. What is missing is launcher integration, exporting a directory at once, and export from a running system. | Getting a result out means a manual command against the right volume file after shutdown. | The launcher calls `inspect_efs.evaluate()` and `inspect_efs.export()` on its volume. No second host-side EidolonFS reader is to be written: `inspect_efs.py` stays the one authoritative, independent extractor. Live export from a running, changing volume is a separate problem and does not block W1. |
| U5 | **Done (28 December). Four inputs, directory records and an operator-bounded replacement.** Before: **Lub programs' I/O is minimal.** Only the first read grant is readable; a write grant is replace-only and at most 4,096 bytes; no directory listing or second file. | Programs can only be filters of one file onto the console. | Read every granted file by index, and an append-only write of any size through the handoff-style workspace. This is the Lub `platform/eidolon` layer and the native file calls, not the compiler. |
| U6 | **Implemented (W3)**. [Operator limits](#operator-limits) govern time and memory. | The factory maximum is 60 s. | Change and save policy without rebuilding the kernel. |
| U7 | **Done (W1): `tools/workbench.py`.** Before: **booting is a 15-line QEMU command and a handmade volume.** | Each session costs setup; a lost volume loses the work. | `tools/workbench.py`: creates the volume once (with `lub1.elf` and the import directory), boots with KVM where available, keeps the volume and OVMF variables between sessions, and backs the volume up before each boot. |
| U8 | **Done**: KVM boots and `validate-kvm` passes on a GitHub runner; see [hardware testing](hardware-testing.md). Before: **KVM boot is untested**. | Everything is several times slower than it needs to be, and stepping costs are unknown. | Earnest runs `make validate-kvm` on the AMD host; any boot failure there is a U-class fix. |

U1, U2, U3 and U7 together are the first deliverable: with them, a
session is "boot, import a Lub file, build it in Eidolon, keep the
binary, run it on later boots". U5 and U6 make the programs worth
writing. U8 makes it fast. Offline export (U4) needs only launcher wiring, which W1 includes.

## Improvements that do not block use

These matter, but a usable system can ship without them and real use
will say which comes first.

- **Lub's ordinary tier, VM and REPL.** Until then Lub is a compiled
  systems language and Luau is the interactive language. That split is
  workable.
- **An in-guest editor: implemented.** See [editing files](#editing-files-in-the-guest-w4);
  host import still covers bulk editing.
- **Exact replay for everything.** Recording works today for every
  image; it is slow where stepping is hot under TCG
  ([mediation study](cpu-mediation-study.md)). Ordinary use runs in
  virtual mode, which costs almost nothing.
- **CPU mediation architecture** (debug-register hybrid, VMX/SVM): see
  the study; not needed for use.
- **Lub-only Eidolon build**, staging, the Lub shell, JIT.
- **Physical hardware.** Q35 under KVM is the target for the deliverable.
- **Multiple volumes, a general VFS, networking.**
- **Live connections, panes and desktops**
  ([plan, section 15](future-systems-plan.md#15-live-connections-panes-and-desktops-l)).
  One thing to keep in mind now: keep a separate handle per input and
  leave room for non-file sources, so that another program's
  output can stand behind it later.

## Proposed sequence

1. **W1: the workbench image and launcher** (U1, U7, U3, U4 offline):
   one image, `tools/workbench.py boot|import|export`, where `export`
   wraps `inspect_efs.evaluate()` and `inspect_efs.export()`, and a
   persistent volume under
   `~/.eidolon/workbench/`. Gate: a scripted session imports a Lub file,
   builds it with `lub1` in Eidolon, runs it, reboots, finds it, and
   exports its output to the host through `inspect_efs`.
2. **W2: keep built programs** (U2): `handoff keep`, then `run` the kept
   ELF on a later boot.
3. **W3: program I/O and limits** (U5, U6).
4. **W4, optional:** recursive directory export, live export from a
   running system; the in-guest line editor is implemented.
5. Earnest uses it; findings become the next list. KVM validation (U8)
   can happen in parallel at any point.
6. Then the first live connection between two running programs
   ([plan, section 15](future-systems-plan.md#15-live-connections-panes-and-desktops-l),
   milestones 1 and 2; Earnest, 26 December 2026).

Each step ends with something Earnest can do that he could not before,
not only a passing gate.
