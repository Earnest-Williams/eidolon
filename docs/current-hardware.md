# Current hardware: discovery, adaptation and historical ports

[Project status](../PROJECT-STATUS.md) · [Verification](current-verification.md)

## Supported by the evidence, not by inference

The integration reference is versioned x86-64 Q35 under QEMU/TCG. UEFI
supplies the memory-map handoff; the kernel then probes CPU and buses.
CPU features are reported through CPUID and, where required, OS-enabled
state is checked before choosing an optimized path. Feature flags are not
benchmarks. PCI discovery walks bridges assigned by firmware and matches
protocol evidence, not merely a bus address or vendor ID. On Q35, it can read
the first PCIe extended capability through [validated ECAM](x64-pcie-ecam.md)
and falls back to conventional configuration if ACPI or the chipset cannot
establish the aperture. The normal
discovery image does not enable every device it finds. VirtIO and NVMe
data paths run in dedicated images.

The AArch64 `virt` sequence is a separate proof: inventory from the board
description; VirtIO MMIO/PCI block and RNG on a bounded request builder;
PCI/xHCI enumeration; and selected USB class I/O. Boot HID keyboard/mouse
support uses boot-protocol reports; supported bulk-only storage reads
capacity and sectors without writing. Enumeration does not imply class
activation. Composite interfaces, hubs, generic HID, audio, UAS, hotplug
and real hardware are not covered by this trial.

- [AArch64 inventory](history/armvirt-m29.md), [VirtIO builder](history/armvirt-m30.md),
  [PCI and USB inventory](history/armvirt-m31.md), [class driver trial](history/armvirt-m32.md)
- [Removable x64 discovery](history/removable-m25.md) and
  [NVMe durability/recovery](current-storage.md)

## How much of the driver is generated?

A recipe or descriptor describes permitted operations and the conditions a
candidate must meet. The request builder binds live addresses, queue
properties, endpoints or packet sizes only after validation. Tests compare
actual useful output to an independent expectation and retain a known
fallback. This is bounded generation inside known protocols, not synthesis
of complete drivers from a black-box device. The [driver lab](driver-lab.md)
and [portable bytecode](history/portable-m21.md) are distinct experiments. The
[generated native XOR](history/native-xor-m24.md) is a bounded code example, not
a generic JIT or USB/NVMe driver generator.

The [composition](composition.md), [generations](history/generations-m22.md), and
[recipes](history/recipes-m23.md) notes show how these ideas connect. Before adding
another claim, distinguish: *found*, *matched*, *performed a checked I/O*,
*recovered from failure*, and *supported as a default*. One does not imply
the next.

## Port catalogue

These demonstrate seed or portable-program bring-up, not ports of M91's
full Lua, broker, allocator and storage stack.

| Family | Included targets and notes |
| --- | --- |
| ARM | [RP2040](history/rp2040.md), [Sitara AM3358](history/am3358.md), [Nintendo AGB](history/agb.md), [AArch64 virt](history/armvirt-m29.md). |
| RISC-V | [RV32 overview](history/rv32.md), [ESP32-C3](history/esp32c3.md), [SiFive FE310](history/fe310.md), [SERV](history/serv.md), [VisionFive 2 / JH7110](history/jh7110.md). |
| Historical | [VAX-11/780](history/vax780.md), [Burroughs B5500](history/b5500.md), [Setun-1958](history/setun.md), [Intel 8008](history/i8008.md), [Z80](history/z80.md). |

The [port registry](../knowledge/ports.json) and [recipe registry](../knowledge/boot-recipes.json)
record per-port assumptions. A boot fixture is not a proof that the
emulator models timing, cache, wear, or other real device behavior.
