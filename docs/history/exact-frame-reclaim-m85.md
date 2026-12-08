# M85: Exact-lease frame reclaim

This is an allocator prerequisite for multiple consumers of the same
pool (item 3 of the integration order). Native Luau previously passed a
count to the allocator-wide scrub sweep. With several owners, that could
scrub somebody else's earlier dirty pages instead of the pages the
current worker meant to release.

The resident now uses `fp_scrub_lease` to reclaim one exact lease.
It accepts a matching owner, index and serial only in the retired,
dirty state without live grants. It zeros just that frame before marking
it free. A mapped page, a quarantined page, or a stale or mismatched
lease makes no change. The general bounded sweep remains available for
allocator-wide maintenance. Default native Luau uses exact reclaim after
clearing its PTE and certifying that CPU access has ended.

The host test places a lower-address dirty peer frame and a neighboring
dirty frame ahead of or alongside the target. They stay charged until
explicitly reclaimed. It also checks zeroed reuse, refusal of stale and
wrong-owner leases, and the modeled DMA quarantine lifecycle. Both Q35
sector profiles repeat the two-owner check with ring-3 workloads, and
the ordinary native Luau and demand-backing regressions check that
exit, reset, OOM and publication semantics are unchanged.

This does not wire NVMe or broker memory into the pool. The DMA test is
a model; there is no new controller or broker integration here.

Reproduce with `make OUT=build-m56 MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool check-guest-native-source check-native-backing-spans`.
See [targeted verification](../../evidence/m85-exact-reclaim/verification.txt).
