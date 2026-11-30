# Future systems plan

> **Status: plan, not delivered.** Nothing here describes current behaviour.
> For what exists, see [Project status](../PROJECT-STATUS.md) and the
> [roadmap](current-roadmap.md). Each item below becomes ordinary milestones
> with their own notes, tests and release-gate evidence. An item is not
> started because an earlier one's Q35 test is green; it is started when
> its dependencies are met and its open decisions are settled.

This plan covers thirteen systems that are not on the roadmap: self-hosting,
kernel update without a full reboot, a detachable boot seed, settings that
inherit, an interface for agents, keyboard input, a clock and timestamps,
multiprocessor support and an IOMMU, networking, real graphics output,
per-object encryption, backup and replication, and logging and crash dumps.

## How to read each section

Every section has the same parts:

- **Goal:** what it is for.
- **Where it stands:** what the code has today, checked against the
  sources at the time of writing.
- **Approach:** the main design choices.
- **Milestones:** steps, each with the evidence that completes it.
- **Depends on:** what must exist first.
- **Risks:** what is likely to go wrong or be hard.
- **Decisions for Earnest:** choices that are the owner's to make.

Sizes are relative: **S** (one focused milestone), **M** (a few),
**L** (a sustained series), **XL** (a long programme).

## Two foundations the list implies

Neither is on the requested list, but several items cannot start without
them.

### F1. ACPI and interrupt routing (M)

The guest kernel programs the local APIC timer at the architectural
default address (`0xfee00000`) rather than discovering it, and ACPI
reading so far covers only the XSDT and FADT, to detect a PS/2 controller
(M26). There is no MADT
parsing, I/O APIC, HPET, MSI or MSI-X support, and NVMe runs with
interrupts masked and polls for completions. Multiprocessor start-up,
networking, USB input and efficient storage all need interrupts routed
properly.

- **Milestones:** parse and validate RSDP, XSDT, MADT, HPET and MCFG
  tables, with refusal on bad checksums or lengths; discover local APIC
  and I/O APIC addresses and IDs; route a legacy interrupt through the
  I/O APIC; enable MSI-X on NVMe, then show polled and interrupt-driven
  completion produce identical results, with a fallback to polling.
- **Evidence:** Q35 runs with and without MSI-X; malformed-table host
  tests; NVMe parity on both sector sizes.

### F2. A general program format and process interface (L)

Today Eidolon runs ring-3 Luau and a broker, plus one earlier image with
a deliberately minimal Linux compatibility layer: console writes, memory
mapping, `brk`, thread-local storage, futex and exit, and no file calls.
Self-hosting, agents that run code, and network services all need to load
and run programs that are not Luau, with files, memory and limits granted
by capability.

- **Approach:** decide the native program interface first (capabilities
  passed at start, object handles instead of paths, explicit budgets),
  then provide a POSIX-shaped compatibility personality on top of it for
  ported tools. Ported tools should not shape the native interface.
- **Milestones:** a written interface specification; a loader for static
  ELF programs with capability-granted files; a personality that covers
  what a ported C compiler needs (open, read, write, close, seek, stat,
  memory mapping, exit, an environment and arguments); a test program
  that reads and writes granted files and is refused everything else.
- **Depends on:** capability-based broker file operations (roadmap).

## Dependency order

| Wave | Items | Why this order |
| --- | --- | --- |
| 0 (roadmap, in progress) | Native entropy; capability-based broker file operations; writable CoW workspaces. | The roadmap's open gate. Workspaces are the sandboxes several items assume. |
| 1 | F1 interrupts; **clock and timestamps**; **logging** (in-memory and persisted); **keyboard** (PS/2); **graphics** phase 1 (framebuffer text console). | Small, independent, and they make every later system debuggable and usable without a serial line. |
| 2 | **Settings that inherit**; **agent interface** v1 (local); **crash dumps**; F2 process interface; **multiprocessor**; **IOMMU** (QEMU). | Needs workspaces, logging and a clock. Multiprocessor support needs F1. |
| 3 | **Networking**; **backup**; **encryption**; **kernel warm restart**; **boot seed** with signed pairs. | Needs entropy, a clock, interrupts and the process interface. Encryption and the seed share keys. |
| 4 | **Self-hosting**; graphics service; real hardware (USB keyboard, AMD IOMMU, a real NIC); phone-held seed; live update with state handoff. | The long programmes, built on everything above. |

The rest of this plan follows the requested order, not wave order.

---

## 1. Self-hosting (XL)

**Goal:** Eidolon builds Eidolon. Building on other hosts is not a goal;
building in Eidolon is.

**Where it stands:** No compiler runs inside Eidolon; the only language
is Luau, and the docs mention self-hosting only to disclaim it. The build
uses clang, `lld-link`/`ld.lld` and Python image tools. Eidolon's own
code is about 12,700 lines of C and 1,300 of C++, but the pinned Luau
0.748 source it embeds is about 398,000 lines of C++. Rebuilding the kernel
needs only a C compiler; rebuilding Luau needs a full C++ compiler.

**Approach:** Self-host in stages, so each stage is useful on its own.

- Stage 1 needs a small C compiler. Candidates are TinyCC, which includes
  its own assembler and linker, or cproc with the QBE back end, which
  needs a separate assembler and linker. Each must be checked against the
  kernel's C11 use and clang-specific flags, and small source changes may
  be needed. The output must be a PE/COFF EFI application for the seed and
  ELF for guests, which decides the linker.
- Prebuilt Luau objects can be a verified, bundled input at first, the
  same way M96 bundles the C++ runtime archives. Whether Luau must
  eventually be rebuilt inside Eidolon is a decision, below.
- Replace the Python image tools with Luau or C equivalents that run in
  Eidolon.
- Under QEMU TCG, a full C++ build would be very slow; full self-hosting
  realistically needs KVM or real hardware.

**Milestones:**

1. **Build inventory (S):** every input, tool and step needed to produce
   each release image, with which can already run in Eidolon.
2. **First compiler (L):** a ported C compiler compiles and runs a test
   program inside Eidolon, using files granted by capability.
3. **C stage (L):** Eidolon's C components are rebuilt inside Eidolon and
   linked with the bundled Luau objects. The result boots and passes the
   release gate. Byte-identity with the clang build is not expected;
   reproducibility within Eidolon is.
4. **Tool stage (M):** image construction runs without Python.
5. **Full stage (XL, optional):** a C++ compiler builds Luau inside
   Eidolon, or Luau is formally kept as a verified binary input.
6. **Closing the loop (M):** Eidolon builds its successor and boots it as
   a trial pair through the existing selector, promoting it only after
   health is confirmed.

**Depends on:** F2; capability file operations; CoW workspaces as build
sandboxes; logging; ideally multiprocessor support and real hardware.

**Risks:** The size of a C++ toolchain. Performance under TCG. Porting
pressure to grow the native interface into "POSIX by accident".

**Decisions for Earnest:**

- Must Luau be rebuilt inside Eidolon, or is a verified bundled binary
  acceptable indefinitely?
- Which C compiler to port first: TinyCC (self-contained) or cproc and QBE
  (smaller and cleaner, but needs an assembler and linker)?
- Is matching the clang build's bytes ever a goal, or only reproducibility
  within Eidolon?

## 2. Kernel update without a full reboot (L)

**Goal:** Keep the baseline kernel resident so the system can be
snapshotted, brought down, updated (for example a driver) and restarted
without the firmware's power-on self-test; and software-managed sleep.

**Where it stands:** Nothing exists for warm restart or sleep. The kernel
receives a bounded handoff from the seed after firmware exit, and boot
trials already pair an exact OS image with a filesystem revision and roll
back after a failed trial. Drivers and EidolonFS live in the kernel.

**Approach:** Three steps, from simplest to hardest.

- **Warm restart.** The running kernel loads a new kernel image, quiesces
  devices (stop the broker and workers, fence EidolonFS, disable the NVMe
  controller), and jumps to the new kernel with a handoff it builds
  itself. Firmware cannot be re-entered after boot services exit, so the
  memory map, ACPI pointers and framebuffer details must be retained from
  the original boot. Durable state (generations, receipts) survives by
  design; volatile sessions restart.
- **Trial semantics.** A warm restart into a new kernel is a trial pair.
  If it fails health, the watchdog forces a full reboot, and the selector
  returns to the confirmed pair. Warm restart never bypasses the selector's
  rollback.
- **State handoff, later.** Carry selected live state (open sessions,
  broker epochs) across the restart. Replacing one driver without a kernel
  restart needs drivers outside the kernel, which the roadmap already
  defers.
- **Sleep.** Software-managed idle (quiesce, stop timers, halt) is
  feasible early. True suspend-to-RAM needs an ACPI AML interpreter for the
  DSDT `_S3` method; the reference ACPICA implementation or the smaller
  uACPI are candidates. That is a large import; defer it.

**Milestones:**

1. **Handoff from a running kernel (M):** the kernel can construct a
   valid handoff without firmware; host tests compare it with the seed's.
2. **Warm restart (M):** Q35 restarts into a different kernel build
   without firmware, remounts EidolonFS cleanly, and passes the native
   suite; the time saved is measured.
3. **Warm restart as a trial (M):** a failing new kernel falls back
   through watchdog and selector to the confirmed pair.
4. **Software idle (S):** a quiesced idle state with measured wake-up.
5. **State handoff (L):** named state survives a warm restart.

**Depends on:** F1 (to quiesce interrupt-driven devices); logging; boot
trial machinery; later, drivers moved out of the kernel.

**Risks:** Devices left in states a fresh kernel does not expect,
especially DMA in flight; this ties directly to the IOMMU. Memory the old
kernel used must be accounted for exactly.

**Decisions for Earnest:**

- Which live state is worth preserving across a restart, beyond durable
  storage?
- Is suspend-to-RAM a goal, given that it requires an AML interpreter?

## 3. The detachable boot seed (M, then L)

**Goal:** A tiny, all-but-immutable seed, separate from the normal boot
drive, backed up in bootable form anywhere. A continuum from passive to
hardcore, up to a mode where the computer cannot boot without the seed.

**Where it stands:** The `trial-selector` EFI image is already a separate
program that owns the choice of OS image and filesystem state, with
durable attempt counting and rollback. Images and states are identified by
digests, but nothing is signed, and nothing ties a pair to a key.

**Approach:**

- **The seed** is the selector plus public verification keys and a
  recovery path. It is small enough to audit and rarely changes.
- **The boot drive** holds signed image and state pairs. The seed verifies
  each signature, for example Ed25519, before launching, and refuses
  anything unsigned or revoked.
- **Three modes:** (1) seed on the internal EFI system partition
  (passive); (2) seed on removable media, with copies kept anywhere;
  (3) seed held off the machine, so booting requires presenting it.
  With encryption (section 11), the seed can also hold or unlock the
  volume key, making a stolen disk useless without it.
- **The phone.** Most current Android phones expose files over MTP, not
  USB mass storage, and UEFI firmware cannot boot from MTP. Realistic
  phone options are: a mass-storage emulation app, which usually needs
  root; the phone acting as a security key over USB or NFC to unlock a
  seed on other media; or network boot from the phone, where firmware
  supports it. This needs a decision, below.

**Milestones:**

1. **Signed pairs (M):** the selector verifies signatures; tests cover
   tampered images, tampered state manifests, wrong keys and revocation.
2. **Removable seed (S):** Q35 boots with the seed on a separate virtual
   disk and refuses to boot with it absent in strict mode.
3. **Recovery (S):** a documented and tested route back after losing the
   seed: recovery codes or an escrowed backup seed.
4. **Key unlock (M, with section 11):** the seed supplies or unlocks the
   volume key.
5. **Phone mode (M):** whichever phone route is chosen, tested on real
   hardware.

**Depends on:** boot trials; entropy and a signature library; section 11
for key unlock.

**Risks:** Losing the only seed means losing the machine. Key management:
where the signing key lives and how updates get signed, which self-hosting
later changes.

**Decisions for Earnest:**

- Which phone route, if any: mass-storage emulation, phone as security
  key, or network boot?
- Where the signing key lives, and whether it may be on the build machine.
- In strict mode, should a missing seed refuse boot entirely, or boot a
  read-only recovery mode?

## 4. Settings that inherit (M)

**Goal:** Optional relaxations, such as re-evaluating code on every
keystroke, are switches that default to off, settable system-wide, per
sandbox and per document. Each level inherits from the one above and can
be overridden below.

**Where it stands:** There is no settings mechanism. Behaviour is fixed per
build profile, and limits such as the broker's input budgets (M62) are
constants.

**Approach:**

- **Typed keys,** each with a declared default, which is always the safe or
  off value for relaxations, plus a range and a description.
- **Levels:** system, then sandbox (a CoW workspace), then document (an
  object, identified by its object ID so a rename keeps its settings). The
  effective value is the nearest explicit setting walking up from the
  document.
- **Stored as EidolonFS objects,** so settings are versioned, snapshotted
  and recoverable with everything else.
- **Changing a setting is a capability,** granted separately from reading
  one. Agents can read effective settings for what they work on, but not
  change them unless granted.
- **First users:** live re-evaluation, keyboard layout (section 6),
  time-zone display (section 7), agent run-code rights (section 5) and
  logging levels.

**Milestones:**

1. **Model and store (M):** keys, levels and resolution, with host tests
   for inheritance, overrides and defaults.
2. **First consumer (S):** one real setting, such as live re-evaluation,
   honoured at all three levels in a Q35 test.
3. **Audit (S):** every change is recorded in the log with who made it.

**Depends on:** CoW workspaces (sandbox identity); object IDs (document
identity); logging.

**Risks:** The settings store growing into a general configuration
language. Settings that silently weaken safety.

**Decisions for Earnest:**

- Can a higher level lock a setting so lower levels cannot override it?
  Overridable-below is the stated rule; locking may still be wanted for
  security-relevant keys.
- Which relaxations should exist at all?

## 5. An interface for agents (L)

**Goal:** Agents get headless access and the right to run code (rather than
live evaluation), within the system's capability and sandbox rules.

**Where it stands:** The foundations exist but are not an agent interface.
The restartable broker forwards checked operations; only the controller
publishes; receipts (M91, M93) record outcomes; and the broker enforces
per-input time and output budgets (M62). There is no agent identity, no
agent protocol and no way for an agent outside the machine to connect.

**Approach:**

- **Identity.** Each agent is a principal with its own grants, budgets and
  audit trail.
- **Authority** follows the namespace design: directory and object
  capabilities, explicit publication records, and resolution that never
  adds rights.
- **Work happens in a CoW workspace.** An agent's changes are a proposal
  until the controller publishes them. That is the existing
  "seal, then the controller commits" model, applied to agents, and the
  natural place for human approval.
- **Running code** is a granted right. Code runs as Luau first, then as
  F2 programs, with CPU, memory, storage and output budgets.
- **A versioned request and response protocol,** headless (no console
  lane). The transport starts with the local mailbox; for agents on the
  host, such as a local model stack, a virtio-vsock channel avoids needing
  full networking; later, the network (section 9).
- **Every action is recorded** with the agent's identity, extending
  receipts into an audit log.

**Milestones:**

1. **Specification (M):** principals, grants, budgets, protocol messages
   and failure semantics, reviewed against the namespace design.
2. **Local agent (M):** an agent principal edits files in its workspace,
   runs code, and has a change published only after approval; tests cover
   refusal outside grants and budget exhaustion.
3. **Host channel (M):** an agent outside the VM drives the same protocol
   over virtio-vsock.
4. **Audit (S):** every agent action is queryable after reboot.

**Depends on:** capability broker operations and CoW workspaces (wave 0);
settings; logging; a clock; F2 for running non-Luau code.

**Risks:** Approval fatigue if every change needs a human. Budgets that are
too coarse to stop a misbehaving agent.

**Decisions for Earnest:**

- What may an agent publish without human approval, if anything?
- Which agents and models you expect to connect first, and from where.

## 6. Keyboard input (M)

**Goal:** Type into Eidolon without a serial line.

**Where it stands:** The native Luau images take input from serial only
(COM1). The separate M26 removable probe image ([note](native-shell-m26.md))
already has a minimal polled PS/2 driver. It checks the ACPI FADT for an
8042 controller, accepts only a controller firmware left enabled in
translated Set 1 mode, never reconfigures it, and reads an unshifted
alphabet plus Return, Backspace and Escape to drive a five-command probe
shell. USB keyboards work only in the separate AArch64 experiment, which
handles boot-protocol HID reports after xHCI enumeration. The console line
editor (PR #2) handles UTF-8, highlighting and editing for serial input.

**Approach:**

- **PS/2 first, starting from M26's driver.** QEMU Q35 provides an i8042
  controller, and many laptops still route their internal keyboard
  through one. Extend the driver to full Set 1 decoding (shift, control,
  alt, symbols, extended keys), interrupt-driven input, and the native
  Luau images, keeping its rule of refusing controller states it does not
  understand.
- **Key events, then text.** A layout table maps keys to characters. A UK
  layout matters here (`£`, and `"` and `@` swapped), chosen through
  settings (section 4). The result feeds the same line editor as serial,
  so editing rules stay identical.
- **Key events for Luau,** such as key down and up, for programs that want
  them; the console checkpoint already lists this as open.
- **USB next.** Port the AArch64 xHCI and boot-protocol HID work to x64,
  because most desktops have no PS/2 port.

**Milestones:**

1. **PS/2 in the native image (S):** typed lines reach the line editor on
   Q35, matching serial behaviour, including symbols and shifted keys.
2. **Layouts (S):** US and UK layouts selected by setting, with `£` typed
   correctly.
3. **Key events for Luau (S):** a test program receives key events.
4. **USB HID on x64 (M):** xHCI and a boot-protocol keyboard on Q35, then
   on your machine.

**Depends on:** F1 for interrupt-driven input (polling works first);
settings for layouts; graphics phase 1 to see output without serial.

**Risks:** The variety of real USB controllers and keyboards; hubs and
composite devices are not covered by the existing USB work.

**Decisions for Earnest:** Which layouts beyond UK and US, if any.

## 7. Clock and timestamps (M)

**Goal:** Real dates and times for files, receipts, logs and settings.

**Where it stands:** There is no wall clock. Budgets use local APIC ticks
and the kernel reads the TSC, but nothing reads the CMOS real-time clock,
UEFI time or the HPET, and nothing on disk carries a date.

**Approach:**

- **Two clocks, kept separate.** A monotonic clock for durations and
  timeouts never goes backwards. A wall clock for dates can be corrected.
- **Sources:** UEFI `GetTime` before boot services exit, recorded in the
  handoff; the CMOS real-time clock afterwards; an invariant TSC (CPUID
  reports whether it is) or the HPET to advance between readings; and
  later, network time (section 9).
- **Everything stored in UTC.** Time zone and display format are settings.
- **Timestamps in EidolonFS** (created and modified per object, and
  publication time per generation) are a format change behind a new
  incompatible feature bit, like the namespace bits. Receipts and log
  entries get times too.
- **Never trust wall time for ordering or security.** Generations and
  receipt IDs stay the ordering source.

**Milestones:**

1. **Clocks (S):** monotonic and wall time available in the kernel, with
   tests that wall-clock corrections never move the monotonic clock.
2. **Timestamps on disk (M):** per-object and per-generation times behind
   a feature bit; older readers refuse such volumes; the inspector
   decodes them.
3. **Timestamps in receipts and logs (S).**

**Depends on:** F1 for the HPET table; settings for time zone.

**Risks:** A wrong or reset real-time clock. Leap-second and time-zone
handling belong in display, never in storage.

**Decisions for Earnest:** Whether files keep a full modification history
(already partly available through generations) or only the latest times.

## 8. Multiprocessor support and an IOMMU (L)

**Goal:** Use more than one CPU, and stop devices from reaching memory they
were not granted.

**Where it stands:** Every image runs on a single virtual CPU. The runtime
docs state there is no multicore TLB revocation and no IOMMU DMA boundary.
The kernel's frame pool, EidolonFS service and broker all assume one CPU.
DMA is managed by quarantine and careful ownership (M87, M88), not by
hardware.

**Approach, multiprocessor:**

- **Start-up:** discover processors from the MADT (F1); start each with
  INIT and startup interrupts; give each its own stack, GDT, TSS and
  per-CPU data.
- **Locking:** introduce locks one subsystem at a time, starting with the
  frame pool. Begin with each existing service pinned to one CPU, so
  concurrency is added deliberately, not everywhere at once.
- **TLB shootdown:** when mappings are revoked, invalidate every CPU's
  translations before reusing a frame. This is the gap the runtime docs
  already name.

**Approach, IOMMU:**

- **Intel VT-d in QEMU first** (DMAR table, `-device intel-iommu`), because
  QEMU emulates it well. **AMD-Vi** (IVRS table) is what your machine
  needs and follows.
- **Map DMA per device** to exactly the frames the device is granted.
  Revocation unmaps and flushes the IOMMU before frames are reused, which
  turns today's careful quarantine into a hardware-enforced boundary.

**Milestones:**

1. **Second CPU (M):** an application processor starts, runs a test task
   and reports back.
2. **Pinned services (M):** frame pool locking and a service on a second
   CPU, with the native suite passing on 1, 2 and 4 virtual CPUs.
3. **Shootdown (M):** revocation tests that prove no CPU keeps a stale
   mapping.
4. **VT-d (M):** NVMe works through the IOMMU, and a deliberate stray DMA
   is blocked and reported.
5. **AMD-Vi (M):** the same on your hardware.

**Depends on:** F1.

**Risks:** Concurrency bugs that tests miss; the fuzzing approach used on
EidolonFS should extend to concurrent operation. IOMMU setup varies by
firmware.

**Decisions for Earnest:** How many CPUs to target first, and whether any
service should stay single-threaded indefinitely for simplicity.

## 9. Networking (L)

**Goal:** Network access for agents, package fetching, backups and time.

**Where it stands:** None of the current docs mention networking. A VirtIO
request builder exists in the AArch64 experiment, and x64 trial images use
VirtIO block, so VirtIO plumbing is not new.

**Approach:**

- **virtio-net in QEMU first,** reusing the VirtIO groundwork.
- **The TCP/IP stack runs in ring 3,** not the kernel, as an F2 program
  with a capability for the network device. lwIP (BSD-licensed C) is a
  reasonable port to start with; writing a stack is a larger project.
- **Network access is a capability.** Nothing reaches the network unless
  granted, and agents get network rights separately from file rights.
- **TLS** needs a library and certificate roots, plus a clock (section 7)
  to check certificates.
- **A real NIC** for your machine comes after the virtual one; which chip
  it is decides the driver.

**Milestones:**

1. **virtio-net (M):** send and receive frames on Q35, interrupt-driven.
2. **Stack (M):** DHCP, then a TCP connection to the host, in ring 3.
3. **Capabilities (M):** a program without a network grant is refused.
4. **TLS and time (M):** a verified HTTPS fetch and network time.
5. **Real NIC (M):** your machine's network chip.

**Depends on:** F1; F2; entropy; clock.

**Risks:** Attack surface. Keep the stack out of the kernel, and keep
network rights narrow.

**Decisions for Earnest:** Which network chip your machine has, and what
the first real use is (agents, packages or backup).

## 10. Real graphics output (L)

**Goal:** A usable display, beyond the static test pattern.

**Where it stands:** The opt-in display probe finds the UEFI GOP
framebuffer, maps it with write-combining or uncached memory types and
draws a static board. The M26 probe image draws text on the framebuffer
with a built-in 5×7 bitmap font covering only the capital letters and `>`.
The native Luau images have no on-screen console, and there is no graphics
service and no GPU driver.

**Approach:**

- **Phase 1, text console:** grow M26's approach into a full console:
  a built-in font covering at least printable ASCII, plus a placeholder
  for anything it cannot draw, with the same highlighting rules as the
  serial editor; then run the same console on screen as on serial. This
  makes keyboard plus screen a complete terminal. Wider Unicode coverage
  follows once names and input allow more than ASCII.
- **Phase 2, virtio-gpu in QEMU:** mode changes and damage-based updates.
- **Phase 3, a graphics service in ring 3:** clients draw into shared
  buffers that the service composes. This depends on the roadmap's
  shared-mapping rules. A Luau drawing interface follows.
- **Your 7900 XTX:** the GOP framebuffer works on it without a driver,
  which covers phases 1 and 3. A native driver is out of scope: the Linux
  driver for these GPUs is very large and loads proprietary firmware.

**Milestones:**

1. **Text console (M):** the console and line editor on screen in Q35,
   with a screenshot test.
2. **virtio-gpu (M):** a resolution change and partial updates.
3. **Graphics service (L):** two clients drawing at once, isolated from
   each other.
4. **Real hardware (S):** the text console on your machine through GOP.

**Depends on:** keyboard (to be useful); shared-mapping rules (phase 3).

**Risks:** GOP gives a fixed mode with no acceleration, so performance
stays limited without a GPU driver.

**Decisions for Earnest:** Is a GOP-only display enough on real hardware
for the foreseeable future?

## 11. Encryption with a key per object (L)

**Goal:** Data at rest is unreadable without keys, and an object can be
genuinely erased on copy-on-write storage and SSDs, where overwriting
cannot be relied on.

**Where it stands:** There is no encryption. The namespace design records
that genuine erasure needs a key per object.

**Approach:**

- **Each object has its own data key.** Data keys are wrapped by a volume
  key. The volume key comes from a passphrase (through a slow key
  derivation such as Argon2id), the boot seed (section 3), or both.
- **Authenticated encryption,** for example ChaCha20-Poly1305, which needs
  no special CPU instructions, or AES-GCM where AES instructions exist. A
  small, audited library such as Monocypher is preferable to writing
  cryptography.
- **Erasing an object** means destroying its key. Old generations, pins and
  SSD remapping can keep stale copies of the wrapped key, so erasure must
  also rotate the volume key: re-wrap every live object key under a new
  volume key and destroy the old one. After that, stale copies are
  useless. The design must say plainly which retained generations are
  affected.
- **Content IDs and deduplication.** Deduplication across objects with
  different keys is not possible on ciphertext, so this interacts with
  content-addressed storage. It needs an explicit decision.

**Milestones:**

1. **Design (M):** key hierarchy, formats, erasure semantics, and the
   interaction with pins, generations and deduplication.
2. **Encrypted objects (L):** a new feature bit; contents encrypted per
   object; tampering detected; older readers refuse.
3. **Erasure (M):** an erased object is unreadable even from retained
   generations once the volume key rotates, with tests.
4. **Seed unlock (M, with section 3).**

**Depends on:** entropy; the namespace object model; boot seed for key
unlock.

**Risks:** Losing keys loses data. Getting the cryptography wrong; use
audited code and test vectors.

**Decisions for Earnest:**

- Passphrase, seed, or both to unlock?
- Whether to give up cross-object deduplication for encrypted data.

## 12. Backup and replication (M)

**Goal:** Copies of EidolonFS somewhere else, restorable with identities
intact.

**Where it stands:** Pins give consistent read-only views of a generation,
the inspector can export individual files, and `efs-recover` handles one
failure. There is no backup format, no incremental copy and no restore.

**Approach:**

- **A send stream:** a self-describing format carrying a pinned
  generation's object records, bindings and content, with digests
  throughout.
- **Incremental:** after the first full copy, send only content not already
  present, using content IDs.
- **Restore** preserves object IDs, so references and settings still work.
  Restoring beside an existing volume needs an explicit choice about ID
  clashes.
- **Destinations:** an image file through the host first, then removable
  media (which needs a USB storage driver on x64), then the network
  (section 9).
- **Encrypted streams** with section 11.

**Milestones:**

1. **Full send and restore (M):** a pinned generation round-trips to an
   image, with the inspector confirming identical contents and IDs.
2. **Incremental (M):** a second send carries only changes.
3. **Verification (S):** a restored copy is checked end to end without
   trusting the sender.
4. **Replication (M):** a standby volume kept current on a schedule.

**Depends on:** pins; the namespace object model; a clock for schedules;
networking for remote copies.

**Risks:** Backups that are never test-restored. Restore must be tested as
often as backup.

**Decisions for Earnest:** Where backups should go first, and how often.

## 13. Logging and crash dumps (M)

**Goal:** Know what happened, including after a crash.

**Where it stands:** Output goes to COM1. Receipts are durable records of
storage outcomes, and the watchdog recovers hangs, but there is no
structured log, nothing persisted for diagnosis, and no record of why the
kernel stopped.

**Approach:**

- **A structured log:** a fixed-size in-memory ring of entries with
  subsystem, level, monotonic time and wall time (section 7), written by
  the kernel and services.
- **Persisted logs** with bounded retention, rotated like M93 receipts, so
  old entries are dropped atomically.
- **Crash dumps** must not depend on EidolonFS, which may be what failed.
  On a kernel fault or watchdog warning, a minimal polled NVMe write stores
  registers, the stack, recent log entries and a frame-ownership summary
  in a small reserved raw area. The next boot imports it into EidolonFS
  and clears the area.
- **Levels and per-subsystem verbosity** come from settings (section 4).

**Milestones:**

1. **Log ring (S):** structured entries replace ad-hoc serial output, which
   becomes one consumer of the ring.
2. **Persisted logs (M):** entries survive reboot with bounded retention.
3. **Crash dump (M):** a deliberate kernel fault produces a dump that the
   next boot imports, on both NVMe sector sizes.
4. **Inspection (S):** a host tool and a Luau command read logs and dumps.

**Depends on:** a clock for wall time; a reserved disk area, which is a
format decision.

**Risks:** Logging in the failure path making failures worse. The crash
path must be as simple as possible.

**Decisions for Earnest:** Reserve a raw disk area for crash dumps, or keep
everything inside EidolonFS and accept losing dumps when it is the failure?

---

## Decisions for Earnest, collected

1. **Self-hosting:** must Luau be rebuilt inside Eidolon, or may it stay a
   verified bundled binary? TinyCC, or cproc and QBE, first? Is matching
   the clang build's bytes a goal?
2. **Kernel update:** what live state to keep across a warm restart; is
   suspend-to-RAM (needing an AML interpreter) a goal?
3. **Boot seed:** which phone route; where the signing key lives; in strict
   mode, refuse boot or boot read-only without the seed?
4. **Settings:** may higher levels lock settings; which relaxations exist?
5. **Agents:** what may publish without human approval; which agents
   connect first, and from where?
6. **Keyboard:** layouts beyond UK and US.
7. **Clock:** full timestamp history, or latest times only?
8. **Multiprocessor:** how many CPUs first; any services kept
   single-threaded?
9. **Networking:** your machine's network chip; the first real use.
10. **Graphics:** is GOP-only enough on real hardware?
11. **Encryption:** passphrase, seed or both; give up cross-object
    deduplication for encrypted data?
12. **Backup:** first destination and frequency.
13. **Crash dumps:** a reserved raw area, or EidolonFS only?
