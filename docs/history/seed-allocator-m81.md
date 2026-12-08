# M81: Seed-owned hybrid frame allocator

This is the first stage of the revision 10 integration sequence. The
M74–M77 frame logic now handles 5,120 frames (20 MiB) from the M80 firmware
span planner. The tests use the same allocator for the original eight
frames and a seed-owned pool with actual firmware pages. The ordinary
native Luau, broker and NVMe profiles are not switched over.

## Allocator contract

- Sorted runs represent physically contiguous frames with the same
  owner and state. The per-frame lease serial is derived from the run's
  first serial and frame offset; splitting does not reissue leases.
  Single-frame mapping, DMA, loan and retirement changes split as
  required. Compatible adjacent runs merge without crossing physical
  gaps or the recovery boundary.
- Limits, reservations and delegation keep their prior semantics. A
  batch checks free capacity and every relevant budget before changing
  descriptors, serials, or caller outputs. Dirty or quarantined frames
  stay charged during retirement and cannot satisfy another admission.
- The seed reserves **16 frames** exclusively for its recovery owner.
  Regular promises apply only to the remaining 5,104 frames. Incoming
  firmware frames are scrubbed on first grant; recycled frames are
  scrubbed only after the last prior access ends.
- Every admitted frame has backing for its worst-case descriptor
  transition. The boot adapter provides one descriptor slot per frame
  up front, including slots for all 16 recovery frames. Since each run
  is nonempty and disjoint, descriptor allocation cannot fail once the
  frame is admitted, even if every run splits to single pages. The run
  table must be large enough before the pool can start. This reserve
  covers the demonstrated allocator recovery path, not arbitrary
  system-wide recovery workloads.

The Q35 table reserves **320 KiB** worst case (5,120 64-byte slots); the
number of live descriptors is normally much smaller. Admission and
descriptor moves have explicit pool-size bounds, but the sorted array
can be quadratic for maximally fragmented bulk work across many
transitions. This milestone does not set a machine-wide memory limit
or establish performance for large RAM sizes.

## Evidence

- The original sanitized M74–M77 host tests and both Q35 sector profiles
  pass with the replacement core.
- The sanitized host test fills 5,104 ordinary frames with selected
  fragmented backing, splits every descriptor, verifies ordinary
  refusal without leaking state, then grants and splits all 16
  recovery frames. It retires and scrubs all 5,120 frames.
- In Q35 the seed takes 5,120 frames from final UEFI conventional
  memory with deliberately separated spans. Two ring-3 tasks use
  actual frames. With normal allocation exhausted and a modeled DMA
  grant outstanding, the recovery owner gets all 16 of its frames
  and uses one in ring 3. An ordinary dirty frame is reclaimed while
  the quarantine stays held. The quarantined frame returns only
  after modeled completion and scrub. No real DMA grant is added by M81.
- The existing M80 demand and broker regressions passed separately.
  Those paths still have their own backing in M81.

Run `make OUT=build-m56 MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool check-native-backing-spans check-guest-broker-multi`.
See [verification](../../evidence/m81-seed-allocator/verification.txt).

Next is the Luau cutover: an explicit owner carrying a backed
reservation, the same arena workload and OOM publication semantics,
and a direct check that worker exit returns every frame. NVMe and
broker ownership, broker routing, and the release gate remain later
steps; this does not mark the unified-ownership invariant as tested.
