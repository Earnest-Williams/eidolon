# M77: Read-only page loans

M77 builds on the M76 budget tree in the bounded frame-pool profile. One
4 KiB frame can have one active loan. Its physical backing and charge
stay with its owner. The borrower supplies a different frame to receive
output, charged normally to the borrower's account. Neither content nor
allocation ownership is transferred by a loan.

## Resident contract

1. Grant only for a live owner lease with no active writable CPU map,
   DMA pin, or existing loan. Require a nonzero distinct borrower; in a
   configured pool it must have an open account. A monotonically
   increasing, non-wrapping loan token binds the grant to that frame lease
   and borrower. This token is internal to the resident, not a user ABI.
2. Map the loan read-only, user-accessible and non-executable. Only the
   registered borrower can map it, and it can have one loan mapping at a
   time. A regular writable map of the loaned frame and modeled DMA
   pins are both prohibited even between borrower invocations.
3. Install a distinct writable, non-executable PTE for the borrower-owned
   output page. The fixture uses the existing bounded ring-3 entry.
   It restores the host CR3 before clearing both transient PTEs and
   acknowledging unmap. This establishes the receipt only within the
   single-vCPU, non-global, PCID-disabled model.
4. Explicitly revoke after the last read mapping is removed. The frame
   cannot be retired while the loan remains, and the borrower cannot
   close its account with an outstanding inbound loan. Retirement and
   scrubbing are still separate steps before reuse.

These operations are synchronous and resident-only. Internal pointers and
handles are scoped to one pool lifetime. The resident identity mapping is
trusted; this does not protect against a kernel write through it.

## Evidence

In Q35, the lender fills the page and the borrower reads all 4,096
bytes twice, each time XOR-transforming them into its separate output.
The resident checks every byte of both pages, account charges, revocation,
and zeroed reuse. The boot volume is byte-for-byte unchanged.
The sanitized host test also checks preexisting CPU and DMA grants,
token and borrower matching, single-map and revocation order,
closed-account behavior and counter exhaustion across 4,096 loan cycles.
See [verification output](../../evidence/m77-frame-loans/verification.txt).

This is not a general IPC transport, automatic worker-exit revocation,
a read-only DMA grant, or an SMP shootdown. It has not replaced Luau
memory allocation, package reads, or NVMe DMA. The next integration gate
is to measure compiler and VM allocation separately before changing
Luau's backing allocator.
