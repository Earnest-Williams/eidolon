# Milestone 24: Eidolon emits native code in the guest

Run `make OUT=build-m24 check-native-xor`. See the root README for QEMU,
OVMF, clang/lld and GNU objdump dependencies. This uses a disposable tagged
Q35 disk, not a physical disk or a system's normal boot target.

M22/M23 created successors by changing profile data. Here the initial
image has **no function body** in its reserved 128-byte executable pool:
the entire region is filled with traps. The guest takes a proven live
CPU binding and emits a 64-byte XOR routine into the successor's **file
bytes**, not into the running kernel's executable mapping.

The encoder is deliberately small. It lowers the same operation either
to eight 8-byte scalar lanes (97 instruction bytes) or two 32-byte AVX2
lanes (36 instruction bytes). It computes each displacement from lane
width, emits a bounded instruction form using the Windows x64 ABI, and
uses no external program text, disk-supplied addresses, uncontrolled
branches or runtime linker. The seed's ordinary CPU proof code is
prebuilt; it is not the emitted 64-byte routine.

The recipe loop stages the successor using the existing paired image
and state transaction, including a separate SHA-256 of the emitted
pool in state. During the trial, the booted image checks its loaded
pool against the recipe and digest before calling it. AVX2 also
requires the live CPU gate and temporarily enabled vector state.
The scalar oracle covers nine unaligned 64-byte inputs with disjoint
buffers, destination equal to either input, and canaries. Incorrect
output leaves the trial without health, so the watchdog rolls back
to the confirmed image. Cold boots reuse a successful build without
writing to the state disk or generating code again.

The host test supplies only the initial seed and optionally chooses a
fault mode. It extracts the pool from the guest's disk, hashes and
disassembles it independently, verifies the PE section is executable and
not flagged writable, and checks the journal and disk counters. The
negative case substitutes OR for XOR in the bounded emitter: canonical
encoding verification still passes for that fixture, the generated
code really executes, and the **independent scalar oracle** rejects it.
On the next cold boot the failed recipe remains suppressed. A separate
check removes AVX2 from an already specialized disk: Eidolon skips the
stale AVX2 routine, builds a scalar replacement, and reuses it on the
next unchanged boot.

This is native code generation and persistent trial installation for a
single operation, not a general compiler, in-place JIT, speed benchmark,
secure boot policy or physical-hardware result.
