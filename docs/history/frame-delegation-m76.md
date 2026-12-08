# M76: Delegated frame reservations

M76 lets a parent divide its existing backed reservation among children
in the eight-frame Q35 prototype. A delegated frame is one promise,
not an additional promise on the physical pool.

- The resident installs up to four account records as one validated
  tree or forest. Each parent precedes its children. The root
  reservations must fit the pool, and each parent's direct grants must
  fit the parent's reservation. A child's limit cannot exceed its
  parent's. This is a fixed, boot-time table; no account reuse or
  run-time creation is included.
- Admission protects unused reservations both across the pool and
  within each ancestor's hard limit. Refused batches allocate nothing
  and do not change lease serials or output handles.
- A frame is charged once to its direct owner and rolls up into the
  ancestor's subtree counters. The status view distinguishes
  local reservation, delegated reservation, direct ownership, dirty
  or quarantined pages, and total subtree usage.
- A closing child cannot accept new work. Its full delegated share is
  retained until its last charged frame is scrubbed. Then the capacity
  returns to the parent, not to unrelated owners. Closing a parent
  requires all children to be closed and drained. Independent root
  accounts preserve M75's close behavior.

## Verification

In the Q35 fixture a parent reserves six frames and an unrelated owner
reserves two. The parent gives three to child A, two to child B and
keeps one. A's fourth request is refused atomically even though its local
ceiling is four. All other promises are then honored, with eight
physical frames allocated and six charged to the parent's subtree.
A later retirement leaves three pages charged until their individual
scrubs. The parent cannot consume the child's share until the final
scrub, and the sibling's data and unrelated owner's charges survive.

The host test also checks a grandchild against an ancestor limit while
the physical pool still has free frames, rejected configurations,
and nested account closure. DMA remains modeled. No production Luau
allocator, NVMe driver, or on-disk format changed.

```sh
make OUT=build MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool check-guest-broker-multi
```

See [verification](../../evidence/m76-frame-delegation/verification.txt).
