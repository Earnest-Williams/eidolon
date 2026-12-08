# M82: Default native Luau uses the seed allocator

This is item 2 of the revision 10 integration order. The default
`guest-native-source` worker uses demand-backed arenas and no longer
links the fixed anonymous backing arrays. The instrumented demand and
spread builds use the same seed path. The eager memory control and
earlier compatibility/fixture builds retain their old behavior for
comparison. The fixed image-staging, stack, mailbox and paging structures
are outside these arenas.

## Ownership and teardown

- The seed selects **5,136 frames** from firmware: 5,120 back the same
  16 MiB compiler and 4 MiB VM limits; another 16 remain exclusively
  available to recovery. The worker's root account has a hard limit
  and backed reservation of 5,120 frames. It never borrows the reserve.
- Per-map preflight verifies every target PTE and lease slot. The
  allocator admits a full batch before the supervisor installs writable,
  non-executable PTEs. The seed records exact leases for each virtual page.
  The runtime still commits arena prefixes in the original 64 KiB
  increments, with the same arena allocator.
- On return from userspace, with the host CR3 restored, the adapter
  clears the PTE before certifying the end of CPU access. It retires
  and scrubs returned pages. Teardown independently verifies that the
  account has no charges before closing it. The generic scrub queue
  is sufficient here because Luau is the only consumer in this profile.
- A replacement worker receives a new boot-local identity only after
  the previous standalone account has closed and all charges are gone.
  This is not the future durable incarnation or operation-stream system.

## Acceptance

- The existing M78 source and retained-table workloads match the eager
  control byte for byte in arena accounting. The spread diagnostic used
  four physical extents in Q35, with a 448 KiB startup and 960-page
  peak, and returned all frames on both sector sizes.
- The default app can seal a draft and then hit OOM. The same prompt
  still evaluates code, but quitting revokes the draft, a commit is
  refused, and the filesystem generation does not change. Repeated
  launches report distinct owner IDs and zero outstanding frames;
  healthy publication still succeeds and survives a cold boot.
- Host tests additionally show that renewal fails while the predecessor's
  modeled DMA is unresolved or retired frames are still dirty.
- An object audit checks that the default runtime references the seed
  allocator and lacks both fixed anonymous arrays.

This is a single-vCPU Q35 milestone. Broker-client memory and NVMe DMA
are still separate, and the unified ownership invariant is not marked
complete. The next item is to move those consumers to the same allocator
and run the reset/recovery matrix against actual NVMe frame grants.

See [verification](../../evidence/m82-luau-seed/verification.txt).
