# A usable Eidolon and Lub: the barriers

23 December 2026. Earnest wants a system he can boot, interact with,
write Lub programs in and use for persistent work, so that its gaps show
up in use rather than in synthetic tests. This document lists what stands
between today's images and that, and separates what blocks practical use
from what is an eventual architectural improvement. It proposes one
image and one host launcher as the deliverable.

Facts are from the code and docs at `main` on this date; where a claim
is reasoned rather than tested, it says so.

## What exists today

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

Every piece needed for "write Lub, build it, run it, keep it" exists in
some image. No image has them together, and the joins between them are
missing.

## Barriers that prevent practical use

Ordered by what a first real session would hit.

| # | Barrier | Effect | Smallest fix |
| --- | --- | --- | --- |
| U1 | **No single image.** The shell with persistent `/work`, background jobs, and in-guest `lub1` builds live in different images; `guest-build-handoff` is not built on the multiprocessor launch path. | A session cannot write, build and run in one boot. | A `guest-workbench` image: `guest-native-smp-probe` plus `EIDOLON_BUILD_HANDOFF`. |
| U2 | **A built program cannot be kept.** `handoff build --compiler` produces a sealed artifact that can be compared or run once (`run-sealed`); only the fixed XOR component can be promoted. | Every run recompiles; no program accumulates. | `handoff keep /work/NAME.elf`: the controller publishes the sealed artifact under a name the operator gives, in one generation with its manifest (the J5 promotion path, generalised from `/system/xor-component`). |
| U3 | **No way to get text in except by typing Luau strings.** No editor; files enter at image build (`mkefs`) or through `fs.write` in the REPL. | Writing a 200-line Lub program is impractical. | Host import: the launcher copies a host directory into `/work/src` as a staged draft at boot, which the operator commits. Later, a line editor (below). |
| U4 | **Export is not wired into a workflow.** Offline export already works: `tools/inspect_efs.py VOLUME --extract /work/PATH --output FILE` (since [M35](history/eidolonfs-m35.md)) selects the newest valid committed generation, or one named with `--generation`, checks `--uuid`, handles sparse and multi-extent files, streams, opens the volume read-only and refuses to overwrite its output. `check_efs.py`, `check_efs_trees.py`, `check_guest_luau.py`, `check_efs_namespace.py` and `check_efs_recover.py` use it. What is missing is launcher integration, exporting a directory at once, and export from a running system. | Getting a result out means a manual command against the right volume file after shutdown. | The launcher calls `inspect_efs.evaluate()` and `inspect_efs.export()` on its volume. No second host-side EidolonFS reader is to be written: `inspect_efs.py` stays the one authoritative, independent extractor. Live export from a running, changing volume is a separate problem and does not block W1. |
| U5 | **Lub programs' I/O is minimal.** Only the first read grant is readable; a write grant is replace-only and at most 4,096 bytes; no directory listing or second file. | Programs can only be filters of one file onto the console. | Read every granted file by index, and an append-only write of any size through the handoff-style workspace. This is the Lub `platform/eidolon` layer and the native file calls, not the compiler. |
| U6 | **The 60-second launch limit** (`GU_LAUNCH_TIME_MAX_MS`) and the 192 MiB compiler budget are fixed. | A long build or a long-running program is killed. | Make the maximum an operator setting, with the current value as its default. |
| U7 | **Booting is a 15-line QEMU command and a handmade volume.** | Each session costs setup; a lost volume loses the work. | `tools/workbench.py`: creates the volume once (with `lub1.elf` and the import directory), boots with KVM where available, keeps the volume and OVMF variables between sessions, and backs the volume up before each boot. |
| U8 | **KVM boot is untested** (only TCG has been run). | Everything is several times slower than it needs to be, and stepping costs are unknown. | Earnest runs `make validate-kvm` on the AMD host; any boot failure there is a U-class fix. |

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
- **An in-guest editor.** A small line editor in Luau (`ed`-like, over
  `fs.read`/`fs.write`) is enough at first; host import covers bulk
  editing.
- **Exact replay for everything.** Recording works today for every
  image; it is slow where stepping is hot under TCG
  ([mediation study](cpu-mediation-study.md)). Ordinary use runs in
  virtual mode, which costs almost nothing.
- **CPU mediation architecture** (debug-register hybrid, VMX/SVM): see
  the study; not needed for use.
- **Lub-only Eidolon build**, staging, the Lub shell, JIT.
- **Physical hardware.** Q35 under KVM is the target for the deliverable.
- **Multiple volumes, a general VFS, networking.**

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
   running system, and the in-guest line editor.
5. Earnest uses it; findings become the next list. KVM validation (U8)
   can happen in parallel at any point.

Each step ends with something Earnest can do that he could not before,
not only a passing gate.
