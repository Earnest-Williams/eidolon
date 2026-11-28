# M33: Cold-bootable updates and named software, on VirtIO and NVMe

Eidolon now stages a bootable successor **and** separate named software objects
on the same test disk. After a full shutdown, a fresh QEMU process can boot the
confirmed update, open the named objects, and run the stored portable program.
The same kernel and disk contract work over native VirtIO and native NVMe.
The fixed EFI selector still uses firmware Block I/O before handoff. After
ExitBootServices, the Eidolon kernel takes over and does its own storage I/O.

## The transaction

1. The fixture starts with one confirmed OS image and its object manifest.
   A separate import area contains a portable EID1 program and a companion
   data object, independently produced by the host test. Neither object is
   embedded in the OS executable.
2. The native kernel validates the input manifest and every imported payload.
   It records and flushes a one-shot attempt so that an interrupted update
   is not automatically replayed at the next cold boot.
3. The kernel writes the OS, state with its named-object manifest, and object
   bytes to the inactive slot. It flushes the device and verifies everything
   by reading it back. The state digest in the existing boot journal covers
   the object manifest; the manifest covers object names, lengths and hashes.
4. The kernel publishes the pending journal record, flushes it, and reboots.
   The selector and then the native trial kernel each verify the selected
   objects. The trial runs the named program from disk before marking health.
   The selector spends attempts only once and promotes matching health.
5. On the next cold boot the confirmed OS and both named objects must match
   an independent full-disk oracle. The host reopens the same backing disk in
   a new QEMU process with fresh firmware variables and verifies that stable
   boot did not rewrite it.

The fault cases cut the QEMU process after completion of the payload flush but
before publication, model a torn journal sector with a bad checksum, and let a
watchdog reset an unconfirmed trial. All must recover the previous OS **and**
its old objects. The torn-sector case is an explicit injected fault, not a
claim about real SSD atomic-write or power-loss behavior.

## Native NVMe path

The Q35 fixture identifies an emulated NVMe PCI controller in the reserved
slot. Eidolon resets the firmware-owned controller, reads the live queue limit
and doorbell stride, builds its own polled admin and I/O queues, enumerates
namespace IDs, and chooses the unique namespace with the correct size, 512-byte
LBA format, and fixture label. It submits native Read, Write and Flush
commands, validates completion identity and status, and never writes the
label sector. A test puts the target on namespace 7 and checks that namespace
1's backing bytes remain unchanged. This is bounded QEMU support, not a
production NVMe driver (no interrupts, DMA isolation, 4 KiB LBA namespace or
physical validation). See the [NVM Express specifications](https://nvmexpress.org/specifications/)
for the controller and NVM command contract.

## Reproduce

Run from the included source tree with Clang, LLD, an ASan/UBSan host C
compiler, Python, QEMU and matching OVMF CODE and VARS files:

```sh
make OUT=build-m33 check-object-wire check-objects check-objects-nvme check-generations
```

The object tests create disposable raw disks. They must not be installed on a
physical system. The format supports up to four named objects of up to 4 KiB
each in this fixture. It is not a mounted filesystem, installer, package
manager, or live script-save API. The next storage interface can reuse the
proved read/write/flush and publication contract without exposing raw blocks
to the Luau shell.
