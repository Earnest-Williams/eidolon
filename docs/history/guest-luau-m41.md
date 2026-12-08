# M41: A REPL that can stay open

M41 addresses the problems found in the first guest Luau release.
The same native Q35 profile now runs long interactive sessions, handles
nested source, and can construct files larger than one mailbox request.

## Build and try

Use the toolchain and source unpacking steps in [M40](guest-luau-m40.md);
substitute `OUT=build-m41` in the build and launcher commands:

```sh
make -j8 OUT=build-m41 check-guest-luau
python3 tools/check_guest_luau.py --machine pc-q35-7.2 \
  --build-dir build-m41 --console scratch.raw
```

On Fedora the guest link needs `gcc-c++` and both
[`glibc-static`](https://packages.fedoraproject.org/pkgs/glibc/glibc-static/)
and [`libstdc++-static`](https://packages.fedoraproject.org/pkgs/gcc/libstdc++-static/),
in addition to the base tools. The package names are from Fedora's
catalog; automated revalidation was on Debian, not Fedora.

## Interactive behaviour

- The kernel renews its CPU, trap and console budgets **at each serial
  input**. There is no 4,096-trap or 64 KiB lifetime limit for a Luau
  REPL. Each input still has a 16,384-trap kernel cap and a 64 KiB
  rendered Luau output cap. Small prints are batched before crossing
  the kernel boundary. The kernel has a separate, slightly larger
  console cap for the prompt and diagnostics.
- Output overflow raises a Luau error and returns to the prompt.
  A check in the Luau interrupt callback asks the kernel for the
  APIC slice remaining; it is not tied to the emulated CPU's TSC speed.
  Pure Luau loops stop with a readable error. The hard timer still
  handles code that does not return to the callback, including the
  compiler or native runtime code.
- Uncaught errors still disqualify that worker's draft from publication.
  A deliberately caught output error can leave an otherwise valid
  sealed draft eligible. A timeout disqualifies the draft.
- If the compiler reports it needs another token at end-of-input,
  `...>` accepts another line without running the incomplete code.
  Use `:cancel` to discard it. A serial line is at most 255 bytes,
  but a continued input can hold up to 64 KiB. `:run PATH` still
  loads only published source.

## Data and diagnostics

`fs.write_at(path, offset, bytes)` writes a chunk up to 4 KiB at an
explicit zero-based offset, creating a file when needed. It does not
truncate an existing file; use `fs.write(path,"")` to start over.
Offsets and scope are checked inside the controller and a sealed draft
rejects further writes. Gaps read as zeros. This is a RAM draft API,
not a lifting of EidolonFS's current 64-dirty-page transaction cap or a
grant of disk staging. It is enough for the tested 9 KiB source file;
a later package should use streaming for larger payloads.

The guest stack is now 1 MiB, and the 64 KiB source scratch buffers no
longer sit on it. The guard page reports `stack-overflow`; other page
faults include CR2. The kernel refuses to replace the reserved Luau
mapping window if it intersects the EFI image, including its BSS and
stacks.

For static-runtime diagnosis use a **separate** output directory:

```sh
make -j8 OUT=build-m41-debug GUEST_RT_DEBUG=1 guest-luau
```

After each worker exits or is revoked, that build emits per-number
counts for syscalls that returned `ENOSYS` plus an overflow count if
too many distinct numbers were seen. Counts are hex. Some fallbacks,
such as `rseq` when unavailable, are expected.

Byte-identical rebuilds mean identical source **and** toolchain/static
archives. The source archive pins Luau, not the builder's glibc,
libstdc++, linker or compiler. A fixed build environment that produces
the same output on different hosts remains open; this release does
not claim that Fedora and Debian builds match.

## Verification

The QEMU regression exercises 5,000 prints in one input, three 25 KB
outputs, more than 2,000 commands in one worker, caught and uncaught
output overflow, depth 900 and the parser's recursion rejection,
multiline continuation/cancellation, soft deadline recovery, and
guest construction and execution of an exact >9 KiB source file.
The independent inspector verifies the saved bytes after reboot.
Both 512-byte and 4 KiB NVMe profiles are covered.
