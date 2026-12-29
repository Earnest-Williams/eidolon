# EidolonOS

Eidolon is an experimental operating-system seed for software agents
([what it is for](docs/purpose.md)). It boots its own kernel on x86-64
UEFI, finds its hardware, runs a native Luau shell and stored programs in
ring-3 sandboxes, and keeps the changes you approve on its own
copy-on-write filesystem, EidolonFS, over NVMe. It is a proof of concept
on QEMU Q35: not a general-purpose OS, and not a claim about physical
hardware.

**No version is stable yet.** Disk formats, ledgers, wire codes, console
commands and APIs can all change without compatibility code until Earnest
declares a stable point. See
[no compatibility commitments yet](docs/current-verification.md#no-compatibility-commitments-yet).

## What you can boot today

The reference image is **`guest-native-source`**: x86-64 UEFI on QEMU Q35
under TCG, one vCPU, 512 MiB, an EidolonFS volume on an NVMe namespace,
and a console on COM1.

```sh
make guest-native-source                  # build/guest-native-source/BOOTX64.EFI
mkdir -p esp/EFI/BOOT && cp build/guest-native-source/BOOTX64.EFI esp/EFI/BOOT/
cp /usr/share/OVMF/OVMF_VARS_4M.fd vars.fd   # your OVMF variable template
printf 'print("hello from /work")\n' > hello.luau
python3 tools/mkefs.py fs.raw --uuid 00010203-0405-0607-0809-0a0b0c0d0e0f \
    --dir /system --file /work/hello.luau=hello.luau
qemu-system-x86_64 -machine pc-q35-7.2 -accel tcg -cpu Haswell -m 512 \
    -nodefaults -display none -monitor none -nic none -serial stdio \
    -drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
    -drive if=pflash,format=raw,unit=1,file=vars.fd \
    -drive if=none,id=esp,format=raw,file=fat:rw:esp \
    -device ide-hd,drive=esp,bus=ide.0,bootindex=1 \
    -drive if=none,id=state,format=raw,file=fs.raw \
    -device nvme,id=nv,serial=EIDOLON,bus=pcie.0,addr=0x06 \
    -device nvme-ns,bus=nv,drive=state,nsid=7,logical_block_size=4096,physical_block_size=4096
```

The integration images bind this one volume identity, so `mkefs` must
use that `--uuid`. Firmware paths differ between distributions; see
[build and test](#build-and-test). After a few seconds the console shows
`eidolon> `. A first session:

```text
eidolon> ls
file 26 hello.luau
entries=1
eidolon> eid
luau> print(1+1)
2
luau> :run hello.luau
hello from /work
luau> fs.begin(); fs.write("notes","example"); fs.seal()
luau> :quit
EIDOLON_GUEST_DRAFT_READY controller commit or discard
eidolon> commit 1
EIDOLON_GUEST_PUBLISHED generation=0002 id=0000000000000001 ...
eidolon> receipt 1
EIDOLON_NATIVE_FS_RECEIPT id=0000000000000001 generation=0002 state=committed ...
```

Shown abridged from a run of the commands above.

### What it does

- **Luau in ring 3.** `eid` starts a sandboxed worker with a native Luau
  compiler, interpreter and REPL; `:run` runs stored source and `:edit`
  opens the [in-guest line editor](docs/workbench.md#editing-files-in-the-guest-w4). The worker
  can stage and seal changes under `/work` but never publish them.
- **The controller publishes.** `commit ID` writes a sealed draft and its
  receipt in one generation; `receipt ID` reports a lost outcome without
  writing again; `discard` drops it. The rules are in the
  [storage contract](docs/storage-contract.md).
- **Stored programs.** `run /work/PROGRAM` starts a committed static ELF
  (Lub's compiler builds them) in a fresh sandbox with time and memory
  budgets and only the capabilities you list (`--grant`). Every end leaves
  a receipt (`launch receipts`). Use [operator limits](docs/workbench.md#operator-limits)
  to inspect, change and save launch budgets. The commands `recordings` and `replay ID` re-run a
  recorded launch exactly. See the [launch contract](docs/native-launch-contract.md)
  and [replay](docs/native-replay.md).
- **Capabilities instead of paths.** `eid-cap`, `eid-cap-rw`, `eid-cap-dir`
  and `eid-working-copy` give a worker one file or directory by identity.
- **System.** `time`, `entropy`, `log`, `settings`/`set`, `memory`,
  `storage`, `interrupts`, `ls`/`find`/`stat`, packages (`pkg ...`),
  `lineage`, `reboot`. `help` lists every command in the image.

### Other images

| Build | Adds |
| --- | --- |
| `guest-workbench` | The image for actual use: background jobs, the Luau REPL and in-guest Lub builds on a persistent volume, driven by [`tools/workbench.py`](docs/workbench.md). |
| `guest-native-smp-probe` | Stored programs on application processors, background jobs (`start`, `jobs`, `end`) and core pools. |
| `guest-model-resident` | The host model link on COM2, durable conversations, restore points (`history`, `undo`). |
| `guest-native-direct` | The former direct-storage profile, as a diagnostic fallback. |
| bare `make` | The original bring-up seed: firmware handoff, CPU and PCI discovery, a composition plan. No shell. |

The full list is in [current runtime](docs/current-runtime.md#select-the-right-image).

### What it does not do

No physical-hardware claim, installer or signed update path; no POSIX
shell, JIT or general process ABI; storage is a bounded prototype on one
volume, not a general VFS. Multiprocessor quotas are calibrated on Q35
only. The gaps per subsystem are in the [project status](PROJECT-STATUS.md).

## Read next

- [Project status](PROJECT-STATUS.md): the current system map and the
  milestone log.
- [Workbench barriers](docs/workbench.md): what stands between these images
  and a system you can use for real work, and the proposed sequence.
- Current design: [architecture](docs/current-architecture.md),
  [storage](docs/current-storage.md), [storage contract](docs/storage-contract.md),
  [runtime](docs/current-runtime.md), [hardware](docs/current-hardware.md),
  [roadmap](docs/current-roadmap.md).
- [Lub convergence](docs/lub-convergence.md): building Eidolon's programs
  with [Lub](https://github.com/Earnest-Williams/lub).
- History: the [bring-up guide](docs/history/bring-up-guide.md) that used
  to be this README (the base seed, the architecture seeds and the early
  milestones), and the [development history](docs/history/README.md).

## Build and test

Requirements: Clang with the Windows x64 target, LLD's `lld-link`, Make,
a host C11 compiler and a PE/COFF-capable GNU `objdump` for `make check`,
Python 3, QEMU system x86-64 with
TCG and Q35, and a matching x64 OVMF
firmware-code and variable-template pair. No compiler runtime, Rust target,
or host disk tooling is needed for the base firmware tests. On Fedora, the corresponding package names are
`clang lld gcc make binutils python3 qemu-system-x86-core edk2-ovmf`; on Debian use
`clang lld gcc make binutils python3 qemu-system-x86 ovmf`.

For the guest Luau target on Fedora add `gcc-c++ glibc-static
libstdc++-static`; the [guest shell guide](docs/history/guest-luau-m41.md)
covers the additional build and runtime assumptions.

```sh
make
make check
```

The VM defaults to a versioned `pc-q35-7.2` profile, one `qemu64` vCPU (the CPU dispatch suite uses `max`),
512 MiB RAM, no display or network, polled COM1, and modern VirtIO block.
Use `make check MACHINE=pc-q35-X.Y` if your QEMU build does not include the
default machine. The runner searches usual firmware locations; if needed,
set `OVMF_CODE` and `OVMF_VARS` to a matching pair. Firmware reads the EFI executable from a disposable QEMU-generated FAT
boot volume. The variable template itself is never edited: every test gets
its own copy. A plain `make` builds only the normal, discovery-only image.
Use `make check` to build and run the dedicated I/O fixtures as well.

`make check` covers the base seed only. To test the layer you changed, use
the focused targets in the [verification guide](docs/current-verification.md#test-the-layer-you-changed);
what the base suite checks is described in the
[bring-up guide](docs/history/bring-up-guide.md#what-the-test-suite-verifies).

## Copyright

All rights reserved; see [LICENSE.md](LICENSE.md). Third-party components
keep their own licences.
