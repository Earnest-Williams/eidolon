# M44: Replace a storage broker without restarting its client

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md). This note describes the historical milestone.

This Q35 profile tests one component boundary from the resident-seed
proposal. The booted kernel, NVMe driver, EidolonFS mount and client
stay up while a storage broker stops or is replaced. The broker and
client are separate ring-3 tasks with private stacks, mailboxes, and
register frames. The resident kernel maps one task at a time and
copies and checks requests across the boundary. The active broker
cannot see the client's mappings or publish arbitrary objects.

## Reproduce

Use the Clang/lld, QEMU and OVMF requirements in
[the C worker guide](guest-worker-m39.md). This fixture does not need
Luau or its C++ runtime.

```sh
make -j8 OUT=build-m44 check-guest-broker
```

The harness boots the `guest-broker` EFI profile on Q35 with a disposable
NVMe image, on 512-byte and 4 KiB logical sectors. At its `broker>` prompt:

- `open` acquires the active broker's session handle. `read` reads the
  counter using it. After replacement, reopen; your old handle is stale.
- `add 17 4` applies an increment of 4 under request ID 17. Reuse the
  same ID and increment to get the same receipt without another write.
  Reusing the ID with a different increment returns `conflict`.
- `query 17` asks for that request's original receipt (or `absent`).
  It works over the same logical endpoint without reopening the old
  handle. It is still tied to the fixture's single client.
- `add 18 1 before` stops the broker after it stages the write in RAM,
  before publication. `add 18 1 after` stops it after durable publication
  but before the client receives a result. These are fixture-only fault
  controls. In either case the command returns `retry` and the client
  can query the outcome instead of guessing.
- `swap bad` rejects a candidate that advertises readiness but gets a
  real counter read wrong. The current broker and its handles remain
  valid. `swap good` promotes the compatible second image. `alive`
  shows client-local progress and the retained handle across switches.

## What the resident side owns

The endpoint, active epoch, client task and storage mount are outside
the broker restart boundary. The broker computes a proposal and issues
separate stage and commit traps. Only the resident kernel may perform
either operation, and only for the authorized request currently in
flight. A death while staged discards the draft. A death after commit
does not remove the receipt. Noise or a second publication request
from the broker is not authorization.

The counter effect and request receipt are stored in the **same** EFS
publication. The fixture ledger is a small file with at most 64
receipts; its header is `EIDBRK1\0`, followed by little-endian
`(request ID, increment, resulting value)` triples. It rejects repeated
IDs with different parameters and refuses new entries when full,
rather than silently forgetting receipts and allowing duplicate
effects. If EFS reports uncertain publication, the endpoint does not
call that outcome absent; it attempts to remount before further
outcome resolution. Request IDs are supplied by one test client, not a
general multi-client identity or durable request allocator.

The acceptance test verifies byte-identical disk contents after a
staged-but-unpublished fault and after a duplicate replay. It also
independently exports the final ledger and boots a fresh QEMU process
to check the stored counter and replay a previous request.

## Boundaries of this proof

This is a single-vCPU, serialized fixture with three embedded broker
images and one narrow storage operation. It is not a general scheduler,
filesystem server, package-to-service deployment pipeline, device reset
demonstration, or transparent retry for arbitrary side effects. A
fresh machine boot starts with the baseline image again; only the
counter and its receipts are persisted. The next useful extension is
to apply the same scoped endpoint and replacement protocol to real
EidolonFS object operations, before moving filesystem internals or the
NVMe driver out of the resident side.
