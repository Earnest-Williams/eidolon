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

The kernel's trap/fault stacks and resident page tables remain kernel-owned
static objects. Codec scratch buffers, code, stack and its mapping table,
and broker code and resident paging tables are not part of this worker
change. The broker's existing task stack/mailbox leases and NVMe grants are
unchanged. This is a single-vCPU native worker result, not a legacy,
multicore TLB or device-DMA revocation claim.
