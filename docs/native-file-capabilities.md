# Native broker file capabilities: first read-only slice

A stable EidolonFS object ID identifies a file. It does not grant permission.
The controller can start a restricted native Luau session with one resident
grant:

```text
eidolon> eid-cap /work/example
luau> local file = fs.granted(); print(fs.stat_cap(file).size)
luau> print(fs.read_cap(fs.granted(), 0, 4096))
luau> fs.close_cap(fs.granted())
luau> :quit
```

The file must exist in the committed view of a random-ID volume. The
controller resolves the path once. The resident then keeps the file ID,
volume UUID, root ID and a minimum generation. Later lookups inspect the
current committed object table, not bindings. Renaming or adding an alias
does not retarget the grant. Removing the last binding makes it stale,
even if another object takes the original name. A quarantined mount is
refused, as are volume/root mismatches and generations older than the grant.
This is not a general anti-rollback protocol.

The Luau value is an opaque, boot-local reference scoped to one worker
incarnation. It is not a transferable credential or an object ID. The
resident authorizes only read, metadata inspection, and close for this
file. The restricted worker gets no ambient /work scope, file-path access,
journal, package lookup, or draft authority. Close and worker teardown
invalidate the reference. Broker process replacement does not transfer or
recreate authority; the live grant stays with the resident. The broker
gate still fences storage and permits each resident operation once.
Reads are bounded to 4096 bytes per call, by the private mailbox.

Plain `eid` remains the legacy path-based compatibility workflow. This
slice does not migrate writes, create, directory traversal, durable grants,
or delegation. A write-capability follow-up needs to bind draft and receipt
identity to the object and volume, not to a transient handle or name.
There is no disk-format change.

Run `make check-efs-host check-guest-file-capabilities` for object-identity
and Q35 coverage. The Q35 fixture checks 512-byte and 4096-byte sectors,
refuses legacy and invalid targets, verifies path denial and handle
lifetime, and replaces the broker during an authorized read.
