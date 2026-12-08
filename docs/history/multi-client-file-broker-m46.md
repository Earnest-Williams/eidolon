# M46: Two scoped clients across broker and client restarts

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md). This note describes the historical milestone.

The new Q35 profile keeps two ring-3 client tasks active on one CPU.
Each has its own saved frame, stack, mailbox, handle table, and file
scope. The serial supervisor interleaves the tasks at input boundaries;
it does not run commands or filesystem commits in parallel.

```sh
make -j8 OUT=build-m46 check-guest-broker-multi
```

Build requirements are the same as the [M45 guide](restartable-file-broker-m45.md).
The fixture image must have `/work/a`, `/work/b`, and `/system` directories.
Client A's `open journal` names `/work/a/journal`; client B's identical
command names `/work/b/journal`. Their open, read, stat, append, and query
commands otherwise work as in M45.

## Three different lifetimes

1. **Broker epoch.** A broker crash or accepted replacement advances the
   epoch, invalidating both clients' old handles. Neither client task
   is restarted. Swapping to a candidate that fails its probe changes
   neither the broker nor the handles.
2. **Client session.** The supervisor derives the lane and file scope
   from the actual task, not its request. A handle is usable only by its
   owner in the live epoch. Ending or restarting that client revokes its
   handles without touching its peer's handles.
3. **Durable operation identity.** An append uses the tuple
   `(lane, namespace, request number)`. The resident looks up the
   namespace and never accepts it from guest request data. The same
   request number can be used independently by both clients, or again
   in a fresh namespace. Exact repeat in the same namespace returns its
   original result. The operation and its receipt still commit together.

## Supervisor controls

- `:a` and `:b` select the client to resume.
- A client's `quit` ends only that client. `:restart` starts a new task
  bound to the same durable namespace so it can recover prior receipts.
- `:new` advances the selected client's namespace durably before giving
  it a fresh task. Old receipts are retained but no longer visible to
  that task; its peer does not change. `:restart` after a cold boot
  continues the latest namespace, not an arbitrary previous one.
  A returning client restarted after `:new` also attaches to that new
  namespace, not its original one. With only an old request number it
  can see no receipt or a receipt for a different operation. This is
  why the storage-lineage plan requires an explicit scope handshake:
  resume must identify the original scope, or the client must explicitly
  start fresh.
- `:good` and `:bad` test broker replacement from the supervisor.
  Guest commands cannot authorize a swap. `:quit` ends the fixture.

The registry at `/system/broker-client-namespaces` defaults to namespace
1 for each lane and is written on the first advance. Its format is
`EIDBNS1\0` followed by the two little-endian 64-bit namespace numbers.
Each lane has a private receipt file under `/system`: `broker-receipts-a`
or `broker-receipts-b`. Each begins with `EIDBFS2\0`, followed by the
M45 48-byte receipt records with an additional little-endian 64-bit
namespace on each record. The path/payload digest encoding is unchanged.
No older namespace is recycled. A lane gets at most 64 retained receipts
across all its namespaces. At capacity, new appends are rejected rather
than evicting a receipt, and the other lane can still write. There is no
acknowledgement or reclamation protocol, arbitrary historical reattach,
or protection against rolling the entire storage image back externally.

## Verified

The harness runs both QEMU NVMe sector sizes. Both clients keep their
own local state while A's request 7 commits and loses its reply. B
cannot read A's receipt or use A's handle; B can commit request 7 for
its own file. The harness ends A's task, proves B still reads with its
existing handle, then resumes A's namespace and recovers its old
result. A fresh A namespace independently reuses 7. Cold replay in
both live namespaces does not write to disk, and independent exports
verify both files, the registry and the exact receipts. A separate
seeded full ledger proves the oldest receipt still replays at capacity
and only the other lane can publish a new append.

After storage rollback, a lane's absent reply can mean a previously committed
receipt was lost. Do not use absence alone as permission to resend. Storage
lineage is needed to distinguish the histories.
