# M29: AArch64 QEMU virt inventory and fuzzing

A new Eidolon discovery image boots directly on QEMU `virt-10.0`, without a
Linux kernel, disk bootloader, or EFI runtime. It takes the device tree
from the AArch64 boot register and uses the board's known early PL011
console. The deliberately small inventory builder is not a general
AArch64 driver suite.

## Independent inventory

- **Firmware description:** reconstructs every device-tree node and raw
  property, plus the reservation map. The independent host oracle is
  libfdt reading QEMU's generated tree. Values of `rng-seed` and
  `kaslr-seed` are not printed; only their presence and length are checked.
  The records include CPUs and topology, RAM, timers, PSCI, GIC and ITS,
  flash, GPIO, RTC, PL011, fw_cfg, clocks, PCI windows, and interrupts.
- **CPU:** reads the boot core's architectural ID and timer registers and
  decodes selected feature fields, including crypto, GIC, PMU, SVE and SME.
  No optional feature instruction or SVE/SME-specific register is used
  unconditionally. The matrix toggles SVE/SME without changing the image.
  CPU count and RAM are checked against QMP, and SVE against its model.
- **VirtIO:** reads all 32 MMIO identities and distinguishes empty windows
  from occupied devices. On a fresh device with status zero it selects
  and reads the advertised feature words, then leaves select zero.
  No feature negotiation, queues, interrupts, DMA, disk write or network
  traffic is set up. QEMU's qtree independently confirms MMIO addresses,
  slot numbers, and device types. The checker also verifies the modern
  version bit and the test block device's read-only feature.
- **PCI and GIC:** reads PCI IDs, class/subclass, revision, header and
  bounded standard/extended capability chains. The host checks all
  enumerated functions via QMP and capability records via emulator
  configuration-space reads. No PCI BAR or bridge numbering is changed.
  Reads GIC distributor identification/type from the address advertised
  by the device tree.

The rich case exposes four CPUs, 768 MiB, GICv3, three occupied VirtIO-MMIO
devices, and four PCI functions (host bridge, NVMe, xHCI and VirtIO RNG).
It has 63 tree nodes, 242 properties and 11 PCI capability records. The
sparse and masked cases catch false positives; 32 reproducible generated
configurations vary CPU model, feature switches, memory, SMP, GIC, storage
and occupied MMIO slots. All 35 use one image. The off-guest sanitizer run
mutates three real device trees, including truncations, corrupted header
sizes/offsets and structure words. Mutated trees never drive guest MMIO.

The important limitation is **inventory, not operational qualification**:
guest-visible descriptions and exposed registers are in scope, but not
host-side settings, behind-controller USB devices, unconfigured PCI
subtrees, per-core instruction conformance, or functioning drivers.
No hardware or storage outside the disposable emulated profiles was
modified.

## Reproduce

Requires Clang, LLD, a host C compiler with ASan and UBSan, Python 3,
QEMU 10 with `qemu-system-aarch64` and libfdt. If necessary set `LIBFDT`
to the library file and `QEMU_ARM` to the emulator executable.

```sh
make OUT=build-m29 check-armvirt fuzz-armvirt
```

References: [QEMU ARM virt machine](https://www.qemu.org/docs/master/system/arm/virt.html),
[Devicetree specification](https://devicetree-org.github.io/devicetree-specification/),
[VirtIO 1.2 register layout](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
