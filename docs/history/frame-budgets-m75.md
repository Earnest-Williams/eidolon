# M75: Backed frame reservations and atomic admission

M75 meters the eight-frame resident pool from M74. This is the first
accounting slice, still confined to the dedicated Q35 frame-pool profile.
It does not change memory allocation in the normal broker or Luau.

The resident configures a fixed table of up to four owners before the
first allocation. For each owner it records a hard limit and a backed
reservation, in units of 4 KiB frames. A limit is not a reservation:
limits may add up to more than eight frames, but reservations cannot.
An unregistered owner cannot allocate in a configured pool.

Admission checks all requested frames before assigning any. It counts
only zeroed pages as immediately available and sets aside the unused
portion of each other owner's reservation. An oversized or unavailable
request does not consume frames, advance the lease serial, or update its
output handles.

Owned, dirty and DMA-quarantined pages all consume the original owner's
capacity until scrub completes. An outstanding DMA grant can therefore
consume part of a reservation: the reservation guarantees total backing,
not additional pages while a device still owns access. After retiring
all live leases, the resident can close an account and release its future
reservation without dropping charges for retained pages. The status view
reports the limit, active reservation and each of those three usage
categories independently. The allocator needs no additional metadata
allocation to refuse, retire or scrub.

The QEMU fixture gives one owner a three-page reservation before the
other tries to take six of eight pages. It refuses that batch, refuses a
separate over-limit batch, and then grants the guaranteed pages. It
checks the closed owner's charges through ordinary reclamation and
modeled DMA completion. The backing disk remains unchanged.

```sh
make OUT=build MACHINE=pc-q35-7.2 check-frame-pool-host \
    check-guest-frame-pool check-guest-broker-multi
```

See [verification](../../evidence/m75-frame-budgets/verification.txt).

Deferred: delegated/hierarchical quotas, dynamic account reuse, charging
non-frame memory and system-wide admission. Metadata and the control
path still have their static allocation as in M74. DMA is modeled, not
an actual IOMMU or device grant. No physical hardware was tested.
