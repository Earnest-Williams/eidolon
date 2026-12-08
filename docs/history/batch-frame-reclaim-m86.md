# M86: Reclaim a batch of retired frame leases

Item 3 requires the allocator to support multiple consumers without
letting one consumer's cleanup affect another's pages. M85 added
exact-lease reclaim. M86 adds `fp_scrub_many`, a bounded, all-or-nothing
reclaim for one owner's specified retired pages. The existing
single-frame API shares the same validation, and the allocator-wide
maintenance sweep remains separate.

The resident supplies a stable, strictly ascending array of frame
indices, expected owner, and individual lease serials. The array
cannot live in the frames it is freeing. The allocator validates all
entries before making any change. A duplicate, wrong owner, stale
lease, live grant or quarantined frame refuses the entire group.
An accepted group scrubs only the supplied frames. Adjacent entries
in the same run are handled together; neither gaps in the list nor
physical gaps are shared. The allocator is still single-threaded;
this is atomic admission, not power-fail atomicity.

The sanitized host test exercises a list with both a contiguous pair
and a separated page. It checks refusal without scrubbing the prefix,
unchanged peer accounting, unlisted pages, stale generations and
full-page zeroing on reuse. The Q35 fixture verifies that a pending
modeled DMA grant on the final entry blocks the entire batch while
another owner's retired data remains intact. Both 512 B and 4 KiB
profiles are covered. The native Luau regression continues exercising
single-lease reclaim.

No NVMe or broker-client memory was moved onto the seed allocator.
Real controller-mediated quarantine, broker-client lifetime, and the
end-to-end item 3 claim remain open. See
[targeted verification](../../evidence/m86-batch-reclaim/verification.txt).
