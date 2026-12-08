# M72: NVMe controller reset and fenced broker recovery

M61 quarantined an NVMe controller when the outcome of a command could
not be established. M72 lets the resident broker recover the controller
on a later request, without retrying the interrupted command or assuming
what reached durable storage. It changes neither the disk format nor
who may publish.

## Recovery contract

1. A missing or inconsistent completion, or loss of controller readiness,
   stops normal I/O. Submission queues, completion queues and the bounce
   page remain reserved. A matched completion with a command error alone
   is not treated as unknown ownership.
2. The next broker request can attempt one controller reset for this
   quarantine. Clear `CC.EN`, wait for `CSTS.RDY=0`, and confirm that
   enable remains clear before touching DMA buffers. Reset the host queue
   indices and phase, clear the rings, enable the controller, and recreate
   the admin and I/O setup. The driver uses the existing fixed iteration
   poll budget, not calibrated hardware timing.
3. Discover the bound filesystem by its expected fixture UUID and verify
   capacity, sector size and write-protect status. The namespace slot is
   not a volume identity. A failed disable, queue setup or rebind leaves
   the controller offline for this boot. PCI bus mastering is disabled
   best effort; that write is not proof of quiescence. Retained DMA
   storage is never handed to anything else.
4. Controller readiness is not durability. Remount through the existing
   filesystem fence, check the live client namespaces and reprobe the
   service before accepting storage work. Old file handles become stale
   when the broker epoch advances. Check the original mutation ID against
   durable receipts. An absent receipt does not independently cause a
   write, and a duplicate explicit request does not publish again.

The reset follows the [NVM Express Base Specification's controller
reset protocol](https://nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0c-2022.10.04-Ratified.pdf).
This is the existing single-controller, one-command-in-flight,
polled Q35 path with coherent PCI DMA. The recovery entry is resident
and synchronous, and only the broker invokes it. This is not a PCI
function-level reset, hotplug protocol, IOMMU isolation, general
multi-queue driver, or recovery in the standalone Luau profiles.

## Verification

Run with the usual QEMU and OVMF prerequisites:

```sh
make OUT=build MACHINE=pc-q35-7.2 check-guest-nvme-reset
```

The dedicated builds run at 512 B and 4 KiB logical sectors and cover
three cases:

- Prepare flush submitted but its completion not consumed. Reset and
  remount show the old root and no receipt before an explicit retry.
- Publication flush returns a matched successful completion, but the
  guest deliberately does not consume it. Reset and remount find the
  durable receipt and a duplicate request does not mutate the disk.
- Controller disable withheld in the test image: the real ready register
  stays asserted, the reset fails closed, later requests get storage
  unavailable, and the backing image does not change after quarantine.

Each case cold boots a normal broker image and checks the journal, the
receipt and the generation. The success cases also check stale handles
and conflicting reuse of a request ID. The separate M63 regression
still exercises a failed filesystem recovery fence. Fault hooks are
absent from normal builds. These fixtures don't simulate late physical
DMA, a real nonresponsive SSD, or an NVMe power cut. No physical hardware
was tested.

See [release verification](../../evidence/m72-nvme-reset/verification.txt).
