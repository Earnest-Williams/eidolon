# x64 PCIe extended configuration (ECAM)

On QEMU Q35, the x64 boot and native console images can use PCI Express
Enhanced Configuration Access Mechanism (ECAM) for read-only boot inventory.
It gives access to all 4 KiB of a function's configuration space, not just
the first 256 bytes available through PCI mechanism 1. Driver writes still
use their existing conventional mechanism; the composition requirements
remain the same when discovery falls back.

The seed reads one checksummed MCFG table through the ACPI 2 RSDP and XSDT,
before leaving firmware. This profile accepts one segment-zero window below
4 GiB. The base is the bus-zero origin even when the valid bus range starts
elsewhere. It rejects duplicate tables, extra allocation records, invalid
alignment, lengths, checksums, reserved fields or bus ranges. After handoff
the kernel also checks that the Q35 host bridge's enabled 256 MiB PCIEXBAR describes
the same physical aperture and that the UEFI memory map shows no conflicting
RAM or other non-MMIO allocation. MCFG alone is not permission to map an
arbitrary address.

During the single-CPU interrupt-off scan, a supervisor-only, uncached
alias maps one read-only 4 KiB function page at a time. This uses the
seed's firmware identity-mapping assumption for the initial page tables,
like the display probe. The original paging root is restored before
driver entry. A conventional read outside the accepted bus range uses
mechanism 1; an extended read outside the range, without an active map, or
at a misaligned offset is rejected rather than truncated to eight bits.
Successful reads can return all ones, which is not an access failure.
When a function advertises a conventional PCIe capability, the inventory
also reports a valid first extended-capability header at offset 0x100.

Run `make MACHINE=pc-q35-7.2 check-pci-ecam`. Host checks include a
nonzero first bus, end-of-aperture and invalid-address cases, and hardware
window and memory-map mismatches. The conventional capability walk ignores
reserved low pointer bits and refuses cycles or pointers below 0x40. Under
QEMU with OVMF, a root port exposes
its AER header at 0x100 while the test disk remains discoverable behind
it; a second boot refuses a duplicate MCFG and emits an identical build plan.

The claim is QEMU Q35 only. Other segments, general ECAM host bridges,
runtime config changes, extended writes, hotplug and physical hardware
are not covered. The boot-history and some dedicated fixture images do
not opt into this path.

References: [ACPI ECAM base semantics](https://docs.kernel.org/PCI/acpi-info.html)
and [QEMU Q35 PCIEXBAR decode](https://github.com/qemu/qemu/blob/v10.0.0/hw/pci-host/q35.c).
