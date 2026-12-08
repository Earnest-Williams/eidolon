# M40: Luau runs inside Eidolon

The Q35 EFI profile boots Eidolon, starts an isolated userspace worker
with `eid`, and compiles Luau source **inside the VM**. From its serial
console you can save source to EidolonFS, reboot, and run it again.
Neither a Linux kernel nor a host Luau process runs the guest script.
The guest worker does use a statically linked GNU C/C++ runtime built
on the host.

## Build and run

Requirements: x86-64 Linux with GNU Make, Python 3, g++ and its static glibc/C++
archives (verified with GCC 14 and glibc 2.41), Clang and LLD, QEMU
x86-64 and an OVMF code/vars pair. Set `OVMF_CODE`/`OVMF_VARS` if your
installation isn't discovered by the harness. The ZIP ships the pinned
Luau 0.748 source archive, not the boot image linked to your system
runtime.

```sh
sha256sum -c vendor/SHA256SUMS
mkdir -p ../.eidolon-toolchain/luau-0.748
tar -xf vendor/luau-0.748.tar.gz --strip-components=1 \
  -C ../.eidolon-toolchain/luau-0.748
make -j8 OUT=build-m40 check-guest-luau
```

The test uses throwaway NVMe images. For an interactive console, make a
disposable regular-file image and boot it:

```sh
python3 tools/mkefs.py scratch.raw --blocks 192 --dir /work \
  --uuid 00010203-0405-0607-0809-0a0b0c0d0e0f
python3 tools/check_guest_luau.py --machine pc-q35-7.2 \
  --build-dir build-m40 --console scratch.raw
```

Enter these at the controller, worker, and controller prompts in order:

```text
eidolon> eid
eid> fs.begin(); fs.write("hello.luau", 'local n: number = 41\nn += 1\nprint(n)'); fs.seal()
eid> :quit
eidolon> commit
eidolon> reboot
eidolon> eid
eid> :run hello.luau
42
```

The REPL has one line per input (255 bytes); use embedded newline
escapes to store multiline text, or provision source on the volume
before boot. `:run PATH` loads up to 64 KiB of published source from
`/work`; the current `fs.write` API can replace up to 4 KiB per call.
Source is compiled in the worker, and only internally produced
bytecode is loaded. `:help` lists the API; `:quit` returns to the
controller. As in M39, sealing never publishes. A worker that has an
uncaught Luau or compiler error cannot publish later in that session.

## Boundary

- Eidolon loads a validated, embedded, static x86-64 ELF. Text is RX,
  mutable data and heap are RW/NX, the stack is guarded, and the kernel
  mappings remain supervisor-only. Pages are reinitialized between
  workers. The 256 KiB guest stack and bounded 24 MiB break / 16 MiB
  anonymous arenas cover runtime allocations, including those outside
  Luau's own 32 MiB allocator cap during compilation.
- The static GNU runtime sees a narrowly implemented syscall subset:
  stdin-independent serial output, anonymous memory, TLS setup, and
  process exit, with minimal startup queries. The kernel recognizes
  `syscall` only on the trusted runtime's executable mapping and
  handles it through its own trap path. No host syscall forwarding,
  ordinary open/run, network, dynamic loader or JIT. Raw compatibility
  calls cannot publish EidolonFS transactions.
- The scoped filesystem interface uses the M39 mailbox and controller.
  A per-input APIC timer bounds guest CPU execution across IPC calls;
  waiting for serial input is intentionally not charged. A worker
  interrupted by the timer or an uncaught error loses its draft even
  after sealing. Only the top-level kernel command `commit` may
  publish a normally exited, sealed draft.
- This is a one-vCPU Q35/OVMF profile, tested on emulated NVMe at
  512-byte and 4 KiB logical sectors, not a general Linux ABI or
  hardened multi-tenant execution platform. The fixture's libc
  startup cookie is not a source of cryptographic entropy. Rebuilding
  Linux runtime libraries at other versions may require adapting the
  narrow compatibility layer.

`check-guest-luau` sends typed source over serial after the boot image
exists. It verifies the exact saved script and derived output with an
independent on-disk inspector, repeats the script after both a guest
reset and a fresh QEMU process, and compares byte-for-byte disk images
for denied, failed, timed-out and discarded drafts.
