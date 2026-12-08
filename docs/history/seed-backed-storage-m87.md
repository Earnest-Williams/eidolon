# M87: Seed-owned NVMe and broker backing

This completes item 3's Q35 acceptance path. The default native Luau
profile and the multi-client restartable broker profile both use the
same seed allocator implementation for their active consumers. The
broker profile runs broker client/service tasks and NVMe under one
allocator instance; the native source profile runs Luau arenas and
NVMe under one instance. The images are still separate. Routing Luau
storage through the restartable broker is item 4.

## Broker memory

Each client and service task claims six pages from its own backed root
account: two mailbox pages and four stack pages. The existing message
fits in the first mailbox page. On each entry the supervisor installs
only that task's page mappings; on return it clears them with the host
CR3 restored, before certifying that user access has ended. Retirement
scrubs the exact lease list and closes the drained account. Restart
renews the account under a fresh boot-local incarnation. Durable
client namespace, operation IDs and receipts are unchanged.

The multi-client test asserts that A's exit releases six frames while
B keeps its original frames and can read its journal. A restarts under
a different owner, then final broker shutdown releases B's leases.

## NVMe memory

Four queue pages and one transfer (bounce) page come from a separate
five-frame backed root account. The controller keeps DMA grants for its
entire enabled interval, rather than relying on the driver noticing
every individual completion. Filesystem callers still receive copies
from the transfer page, not raw DMA into their own memory.

On uncertain completion all five issued frames are quarantined.
The allocator will not scrub or reissue them. Only a revalidated
PCI function and successful controller disable with ready-clear allow
the old grants to be ended. The allocator then scrubs the old lease
list before new queue backing is acquired. A failed PCI preflight or
disable keeps the old pages held. A failure after successfully
disabling the old controller keeps newly issued pages held if the
replacement controller's ownership has not been discharged. Clearing
bus mastering is not treated as a completion receipt.

## Evidence and limits

The existing M72–M73 matrix runs on both 512-byte and 4 KiB sectors
and now checks the lease events in every case. It checks quarantine
and allocation refusal before reset; ordered return after confirmed
disable; retention on failed PCI/disable; and renewed quarantine
after post-reset volume mismatch. Mount fence, broker reprobe and
exactly-once disk outcomes are still checked. Native source, frame
pool, span and broker recovery regressions also passed. See
[targeted verification](../../evidence/m87-storage-leases/verification.txt).
The exact-archive gate report is a separate artifact.

The guarantee is scoped to the single-vCPU Q35 emulation contract.
No real hardware or IOMMU proof is claimed. Historical compatibility
and standalone fixtures continue to use their original static backing.
Fixed seed image, page tables and recovery structures are not anonymous
client or DMA allocations, and the broader all-memory ownership
invariant should not be read as finished across every image.
