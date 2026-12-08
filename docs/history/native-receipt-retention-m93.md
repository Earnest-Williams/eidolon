# M93: bounded rolling receipts without replay

M91 and M92 refused new ordinary native filesystem publications after 64
receipts. M93 retains the last 64 receipts while accepting new, strictly
increasing commit IDs. No new disk format or separate mutable watermark
is introduced. The latest receipt in the last published generation
supplies the high-water mark.

At capacity, the controller removes the oldest receipt in the same draft
as the new data and receipt. One publication makes all three changes
visible. A cut before publication preserves the older ledger. A lost
reply after publication is resolved by the new receipt after recovery.

| Lookup | Meaning |
| --- | --- |
| RECEIPT | Exact retained ID was published; reports its generation. |
| ABSENT | A new ID above the high-water mark was not found on the fenced volume. |
| RETIRED | ID at or below the high-water mark has no retained entry. It may have been pruned or skipped; this is not evidence it executed, and it cannot authorize a new commit. |
| CONFLICT | A retained ID was presented with a different mutation fingerprint. |
| STORAGE / QUERY_REQUIRED | The outcome is not established by this reply. Do not replay under a fresh ID because of this status. |

Keep the original receipt outside the rolling table if you need to
verify an outcome later. An external rollback or clone needs its own
replay fence or publication namespace. The table cannot establish what
happened in a future generation erased by restoration of a whole disk.
This profile does not promise cross-volume replay handling.

Both QEMU NVMe sector sizes publish 66 changes, cut before and after
the first roll, check warm/cold refusal of retired IDs, and independently
export the exact retained IDs and file. The M91 recovery, M92 ingress
and parity suites remain in the gate. The old default image is unchanged.
