# M32: Build a USB class driver after discovery

Eidolon now uses its xHCI device inventory as input to a driver builder.
On the AArch64 QEMU `virt-10.0` image, enable both boot options:

```text
eidolon.drivers=on eidolon.usb=on
```

Use them as the value of QEMU's `-append` option. With only
`eidolon.drivers=on`, USB still enumerates without enabling class endpoints.

## From descriptors to I/O

The builder matches the standard interface contract, not a vendor or product
ID. It takes a validated configuration descriptor and live bus speed, finds a
supported class, and compiles a request program. It binds the discovered USB
configuration, interface, endpoint addresses, directions, packet sizes,
polling interval, and supported SuperSpeed burst. A verifier checks those
fields against the descriptors and checks the exact sequence of allowed
operations before xHCI configures the endpoints. This is generated bounded
bytecode, not machine-code generation.

- **HID boot keyboard and mouse.** The programs set the boot protocol and
  submit interrupt-IN transfers. The keyboard program checks the standard
  eight-byte report and skips rollover/error usages; the mouse program
  reads the three-byte relative report. The test injects a synthetic key and
  relative motion through QEMU and compares the actual reports. An idle
  input device is logged as no input, not as proof that I/O succeeded.
- **Bulk-Only SCSI storage.** The program builds the discovered bulk IN/OUT
  endpoints. It sends TEST UNIT READY and READ CAPACITY(10), then generates
  READ(10) requests for the first and last logical block at the live block
  length. It checks the status wrapper's signature, tag, residue and status.
  The command generator emits only TEST UNIT READY, REQUEST SENSE,
  READ CAPACITY(10), and READ(10). There is no storage write command.
  Backing bytes are verified independently and checked for change.

One DMA page is owned by the xHCI trial and a single transfer is submitted at
a time. Device slots are torn down before memory reuse. Timeouts and unsupported
or malformed results do not promote the trial to a working driver. The rest of
the board keeps inventorying after a rejected or faulting storage device.

## Verification

```sh
make OUT=build-m32 check-armvirt-usb-class check-armvirt-pci-usb check-armvirt-drivers fuzz-armvirt
```

The seven new QEMU scenarios cover mixed HID and storage, USB 2 High Speed and
USB 3 SuperSpeed storage, 512-byte and 4 KiB logical blocks, unsupported 8 KiB
sectors, a host-injected storage failure followed by working HID, idle input,
and enumeration without class I/O. The planner/verifier and read-only command
builder ran 400,000 new host-side cases under address and undefined-behavior
sanitizers. Class activation never sends fuzz input to guests or peripherals.

## Scope

This is a boot-time trial on directly attached emulated devices, not a
persistent input or block-device subsystem. It supports a single configuration
with one interface and no alternate settings when building class drivers.
M31 inventory still sees other interfaces and configurations, but the USB
tablet, audio, generic HID reports, UAS storage, composite devices, hubs,
hotplug, and physical hardware are not class-driver targets here. Bulk
transport errors are fail-closed rather than attempting command recovery.

Specifications: [USB HID 1.11](https://www.usb.org/sites/default/files/hid1_11.pdf),
[USB Mass Storage Bulk-Only Transport](https://www.usb.org/sites/default/files/usbmassbulk_10.pdf)
and [Intel xHCI 1.2](https://cdrdv2-public.intel.com/625472/625472_xHCI_Rev1_2b.pdf).
