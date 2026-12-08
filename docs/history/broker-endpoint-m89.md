# M89: Restartable broker endpoint

This starts item 4 by separating the restartable resident broker from
its standalone console and client binaries. The default native Luau
image is unchanged: this milestone does not route its storage.

The resident supplies one zero-initialized, long-lived EidolonFS mount
to `b_service_start`. The service binds and opens it through the
existing durability fence and validates the first service image.
Recovery reuses that exact mount object, rather than keeping a second
filesystem state. The filesystem engine and publication authority
remain resident.

`b_service_request` accepts an assigned client lane and a bounded
mailbox. It copies the request to resident storage before handing it
to the existing broker path. Scoped handles, immutable copied input,
durable operation receipts, replacement, and the remount/probe fence
are unchanged by the endpoint extraction. The standalone console now
uses this same interface. The broker service object can be built with
neither the standalone console nor its client image.

Verified on both Q35 sector sizes: the legacy and scoped broker tests,
multi-client isolation and service replacement, failed flush fences,
and all 12 NVMe reset scenarios. The standalone broker still boots and
uses exactly one service endpoint. The build audit checks the
service-only object for the two entry points and for absence of
standalone console/client dependencies. See
[targeted verification](../../evidence/m89-broker-endpoint/verification.txt).
The full gate report is shipped separately to bind it to the ZIP hash.

Item 4 acceptance is still open. A native Luau worker has not yet made
an operation through this endpoint. The next slice is the transport
and context handoff, followed by a single live Luau session proving
lost-reply reconciliation by exact receipt without a second mutation.
