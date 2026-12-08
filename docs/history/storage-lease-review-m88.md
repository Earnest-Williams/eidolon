# M88: Follow-up to the item 3 review

M87 returned stopped client backing but kept the rejected candidate's
backing and immediately reacquired backing for the old service after a
successful switch. It also renewed a drained standalone root without
rechecking whether the released reservation was still available.

- A rejected candidate now returns its own six pages. A successful
  switch returns the old service's pages; an inactive slot gets backing
  only when a later probe starts it. A fenced or faulted service also
  returns those pages. The active peer and durable receipts are unchanged.
- A closed standalone root is renewed only if the new reservation fits
  in ordinary, currently free frames after accounting for outstanding
  backed promises. Dirty pages, quarantined pages, and recovery-only
  frames are not available. Refusal leaves the old account closed, and
  the proposed new identity is not installed.

On each Q35 sector profile, the broker test checks the exact take/return
events on rejection and on successful switch and continues to verify its
two live clients. The host test distinguishes dirty pages from free
pages and verifies renewal still refuses when another root is promised
one of the remaining free frames. Both broker recovery profiles and
all 12 M87 NVMe reset cases passed. No controller protocol changes or
physical hardware testing were made.

See [targeted verification](../../evidence/m88-storage-review/verification.txt).
The full release report is supplied separately to bind it to the ZIP hash.
