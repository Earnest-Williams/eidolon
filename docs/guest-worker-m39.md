# M39: An isolated Eidolon guest worker

This milestone moves the shell's storage authority boundary into Eidolon.
Booting the dedicated Q35 EFI image and typing `eid` starts a real x86-64
CPL3 worker with a serial command loop. **It is a freestanding C test
worker, not a Luau port.** The M38 Linux shell and its tests still work,
using the same request dispatcher as the guest.

## Run in QEMU

Build the Q35 image and run the automated keyboard/serial test with the
existing firmware/toolchain configuration:

```sh
make -j8 OUT=build-m39 check-guest-worker
```

This expects Clang, `ld.lld`, `lld-link`, QEMU x86-64 and matched OVMF
code/vars. Set `OVMF_CODE` and `OVMF_VARS` if not installed in the
locations recognized by `tools/check_boot.py`. It creates its own
disposable 512-byte and 4 KiB NVMe namespace images. For an interactive
run, from the extracted bundle:

```sh
python3 tools/mkefs.py scratch.raw --blocks 192 --dir /work \
  --uuid 00010203-0405-0607-0809-0a0b0c0d0e0f
python3 tools/check_guest_worker.py --machine pc-q35-7.2 \
  --build-dir build-m39 --console scratch.raw
```

At the `eidolon>` controller prompt use `eid`. At `eid-c>`:

```text
begin
write proof native guest write
read proof
seal
exit
```

Back at `eidolon>`, enter `commit`, then `reboot`. Enter `eid`
and `read proof` to see the committed value. There is no implicit
publication on seal, exit, or reboot. The controller's `discard`
drops even a sealed draft. The worker blocks for serial input; this
profile has one worker at a time and console-idle time is not charged
as a CPU timeslice. No physical-machine use is needed or supported.

## Process and storage boundary

- The worker is linked from freestanding C as a separate flat image.
  It enters using `iretq` at CPL3. Dedicated page tables expose RX
  code, an RW/NX mailbox, and an RW/NX guarded stack. The kernel
  identity mapping is supervisor-only. The GDT/TSS disables user
  port I/O and provides the supervisor exception stack. Only the one
  gate via `int 0x80` is exposed to user code; fast syscall entry
  points are disabled and all other IDT
  gates have DPL0. The trap path copies register state from the
  supervisor stack and restores the kernel CR3 before returning to C.
- The four operations are bounded serial input/output, scoped
  storage request, and exit. Request/reply passing uses a fixed
  mailbox; no user pointers or arbitrary DMA reach the controller.
  Each worker has a fresh session and a cleared stack/mailbox.
  The C dispatcher grants scope `/work` and no direct-to-disk
  staging capability. Object and transaction handles stay in
  the controller. The guest process cannot request publication.
- A normal exit may leave one sealed draft for the controller
  to consider. The controller alone accepts `commit` and calls
  `es_publish`. If the timer or a fault stops the worker, the kernel
  revokes the session and aborts its draft, even if it was sealed.
  Each CPU slice is bounded by a one-shot xAPIC timer and the
  total session also has request and output budgets.
- The launcher is specific to one-vCPU Q35/OVMF with low identity
  mappings, an xAPIC and NX. It saves/restores legacy x87/SSE state
  and does not expose AVX or user FS/GS-base instructions. This is
  not an arbitrary ELF loader, general scheduler, audited
  multi-tenant sandbox, or guest C++ runtime.

The interactive test verifies CPL3 and confirms that a stalled CPU,
invalid instruction, guard-page access, supervisor-page access,
write to RX code, execution from an NX page, or direct port I/O cannot
publish a draft. It compares disks byte-for-byte after failures
and after sealing without commit. Controller-approved data is
verified after an in-guest reset, a fresh QEMU process, and by the
independent filesystem inspector.

## Next boundary: real guest Luau

The Luau compiler and VM currently link against the Linux host's C/C++
runtime. To run them here we need worker heap mappings, a bounded
allocator, and a runtime/loader path. Deliver those inside the same
CPL3 boundary. Then have the interpreter load published source over IPC,
run it, and let the controller publish its sealed result. An upstream
VM running in the kernel or only re-reading a host-produced output
does not meet the guest shell goal.
