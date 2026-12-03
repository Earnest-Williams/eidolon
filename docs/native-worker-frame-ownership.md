# Native worker frame ownership

The default x64 native Luau worker is admitted as one child of the resident
native-memory budget. The allocator checks the child's entire reservation
and acquires all fixed frames before admitting it. A refused admission
does not allocate a child identity or grant a subset of its frames.

| Owned by the worker | Admission |
| --- | --- |
| Executable and data pages | Only the verified ELF load pages; allowance of 1,024 |
| User stack | 256 pages, with its low guard unmapped |
| Mailbox | Two pages mapped read/write and non-executable |
| Private CR3 hierarchy | Eight upper/identity/high tables and 24 runtime-window page tables |
| Interpreter and compiler arenas | Up to 5,120 pages, backed in batches on demand |

At boot the seed budgets the full bound plus 16 emergency frames and the
separate NVMe and broker task reservations. Ordinary worker admission
cannot use the emergency frames. The mailbox is virtually contiguous but
need not be physically contiguous. The supervisor copies the message in
and out while the caller is stopped. Broker and codec entries explicitly
use their resident page-table root, never the active native worker's root.

After an exit, failure, processor fault or timeout, trap return has already
restored resident CR3. These profiles run without PCID or global user
translations. Teardown unmaps the worker addresses, invalidates the private
paging root, drops supervisor aliases, retires and scrubs the issued leases,
then drops the drained account. A fresh worker has a new child identity,
even if it receives the same physical pages.

## Verified behavior

`make check-guest-native-source` checks the default image with 512-byte
and 4 KiB Q35 NVMe namespaces. It verifies the complete frame-accounting
baseline after failed and successful Luau runs, including deadline and OOM
cases, and after each of 104 launches per sector size. It also checks
mailbox operations that cross the page boundary. An otherwise equivalent
leased native ABI fixture raises actual CPL3 exceptions and expires the
APIC timer; it must return to the same full frame baseline after each.
`make check-native-backing-spans` covers fragmented firmware backing.

## Native codec scratch

A native decode opens a separate child account under a codec-only reservation,
so the stopped Luau worker can keep its full reserved budget. The maximum is
42 pages: one leaf page table, up to four executable pages, four stack pages,
17 input pages and 16 output pages. Only the required executable and buffer
pages are taken. Each page is mapped separately; the buffers do not require
physically adjacent frames. The resident CR3 hierarchy borrows only the leaf
while the codec is running. It drops the leaf before scrubbing and returning
all leases, including on faults and APIC expiry. Output is copied only after
the worker reports the exact requested length. Filesystem staging and object
hash validation remain supervisor-owned, not decoder mappings. Compatibility
profiles still use their static codec scratch.

`make check-guest-native-packages` checks the full frame baseline after
nested reads, checked installs and bad compressed objects. Its optional
`GUEST_PKG_TEST=1` fixture also checks the APIC timeout and a successful retry.

## Native broker slots

A native service slot leases its stack, mailbox, executable copy and leaf
page table. The executing slot and a candidate are budgeted separately so a
probe does not consume the old owner's frames. Rejection returns the
candidate's frames, and successful replacement returns the old slot's frames.
Both paths restore the host CR3 and remove the departing slot's mappings
before scrubbing its leases.

Upper resident paging structures, immutable source images, kernel trap/fault
stacks and supervisor metadata are kernel-owned. This is a single-vCPU
native result, not a legacy, multicore TLB or IOMMU revocation claim.
