# M31: PCI VirtIO and xHCI USB child discovery

The AArch64 QEMU `virt-10.0` image now has two independent ways to reach
the M30 block and RNG request programs. It also walks from the PCI host to
an xHCI controller and issues real USB descriptor requests to devices
connected directly to its root ports. By default it still only inventories.
Opt into the boot trials with `-append eidolon.drivers=on`.

## PCI VirtIO

The guest reads the ECAM and PCI memory apertures from the machine’s device
tree. On the supported QEMU root host it checks for coherent, untranslated
DMA and refuses active endpoints or configured downstream bridges. It sizes
idle endpoint memory BARs with decoding disabled, assigns a temporary
non-overlapping range within the 32-bit aperture, and enables memory access
and bus mastering with interrupts disabled. It tests one function at a time,
quiesces it, restores PCI command and BAR state, and reuses the temporary
window. If quiescing fails, it disables decode and bus mastering, keeps the
DMA arena quarantined, and stops the remaining PCI trials.

Modern VirtIO capabilities are decoded out of a bounded PCI config
snapshot. The decoder rejects cycles, duplicate structures, overlaps,
misalignment, and regions outside their BARs. The PCI transport handles
feature negotiation, notification offsets and widths, and queue setup.
The MMIO transport remains available. Both run the **same** verified
request-program compiler and executor. A test puts both transports in the
same VM using the same backing bytes, and compares their generated request
programs and read results. Disk I/O is read-only.

## USB

The xHCI driver validates register regions, resets and starts the host,
sets up command and event rings, then walks the root ports. For each
connected device it allocates a slot, prepares endpoint zero for the port
speed, assigns an address, and issues standard GET_DESCRIPTOR transfers.
It reads and validates the device and configuration descriptors, and records
USB version, vendor/product ID, interfaces and alternate settings,
endpoint direction/type/packet size, and SuperSpeed endpoint companions.
It distinguishes controllers even when they temporarily reuse the same BAR
address, and records empty ports as well.

The live test fixtures cover Full Speed audio (multiple alternate settings),
High Speed keyboard, tablet and mouse, and SuperSpeed mass storage.
Enumeration stops after descriptors. There is no SET_CONFIGURATION,
HID report or storage I/O, downstream hub traversal, hotplug watcher,
interrupt delivery, or physical hardware testing. A direct USB device
can be identified without having a class driver.

## Verification

```sh
make OUT=build-m31 check-armvirt-pci-usb check-armvirt-drivers fuzz-armvirt
```

The new matrix checks mixed transports and USB on one image, low and high
ECAM, multiple distinct controllers, audio alternate settings, empty
ports, opt-out, and refusal of untranslated PCI assumptions with an SMMUv3
IOMMU. The host test reads back PCI command registers and BARs after boot
and compares discovered devices and speeds with the QEMU fixtures and HMP
USB inventory. A separate ASan/UBSan harness fuzzes PCI capability maps and
USB descriptor streams; it never sends mutations to actual peripherals.

References: [VirtIO 1.2, PCI transport](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)
and [Intel xHCI 1.2, rings and USB control transfers](https://cdrdv2-public.intel.com/625472/625472_xHCI_Rev1_2b.pdf).
