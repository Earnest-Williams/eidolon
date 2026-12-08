# M30: Peripheral discovery to live driver composition

Eidolon’s Arm image still inventories the QEMU `virt` board without attaching
a driver by default. Boot the same image with `-append eidolon.drivers=on` to run
read-only peripheral trials. The first two device classes are modern VirtIO-MMIO
block and entropy. The DMA executor is restricted to the coherent, untranslated
32-slot MMIO aperture on this emulated board. There was no physical testing.

## What happens on boot

1. Inventory the full device tree and exposed buses. For direct VirtIO MMIO
   endpoints, join the register window, coherent-DMA contract, and interrupt
   controller and specifier declared by the board with live device ID and
   transport revision. Unrelated endpoints remain inventory-only. DMA is
   refused when the direct/coherent platform contract is not met. IRQ routing
   is recorded; the executor polls instead of enabling these interrupts.
2. Re-read the live device features. Negotiate only the modern transport and
   the block bits this implementation understands: segment limits, logical
   block size, and read-only media. Keep the advertised and negotiated masks
   distinct. Read queue and block geometry from the device rather than a
   per-slot table.
3. Compile a request program in RAM. Block programs encode the request header,
   one or two input segments, and a status byte; the RNG program encodes an
   input buffer alone. The program adapts to device type, block size, segment
   limits, and queue capacity. This is bounded bytecode, not generated native
   code. Neither code generation nor the validator accepts arbitrary addresses,
   registers, jumps, or a write/erase disk operation.
4. Independently validate the program’s queue and buffer bounds and its wire
   shape. The transport materializes descriptors only for fixed guest-owned
   buffers. It runs actual read requests and checks the reported head,
   length, device status and, for block I/O, config generation before and
   after I/O. The boot trial reads the first and last logical blocks; the test
   oracle independently checks their digests against the backing bytes.
   The RNG trial checks a bounded completion length without logging random
   material or crediting it as trusted entropy.
5. Reset the endpoint before reusing its DMA arena. Read errors, unsupported
   geometry and unexpected completions are rejected. If reset does not
   complete, the transport quarantines the arena for the rest of this boot.
   This is a boot trial, not a resident storage or entropy API.

The version 2 register map and device protocols are from the
[OASIS VirtIO 1.2 specification](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
QEMU [blkdebug](https://www.qemu.org/docs/master/devel/testing/blkdebug.html)
injects the lab read error. A second disk and the RNG still run after that fault.

## Verification

Run with Clang, LLD, an ASan/UBSan host C compiler, Python, libfdt, and a QEMU
that supports `virt-10.0`:

```sh
make OUT=build-m30 check-armvirt-drivers fuzz-armvirt
```

The driver matrix checks GICv2/v3, multiple endpoints at different addresses,
512/2048/4096-byte block geometry, early refusal of 8192-byte geometry, a
writable backing device that is never written, legacy transport refusal, an
inventory-only run, missing DMA metadata, an injected block I/O failure, and
no attached peripherals. The driver compiler/validator gets 200,000 generated
capability and bytecode cases under ASan/UBSan. The separate motherboard survey
keeps its 35 QEMU profiles and 150,000 FDT parser mutations. Fuzzing takes place
in host-side pure code, never by feeding arbitrary MMIO addresses to a guest.

## Scope

This proves that one generic transport can build different working drivers
from discovered device contracts. It does not infer proprietary register
semantics from IDs. Nested buses, PCI transport and PCI BAR allocation, IOMMU
mappings, noncoherent DMA, interrupt-driven I/O, boot persistence, disk writes,
and the rest of VirtIO-block’s optional features are not implemented by this
trial. An advertised capability is not an exercised capability. A useful
follow-up is to reuse the same block and RNG programs over PCI VirtIO, then
bring a second bus into the model through xHCI and USB descriptors.
