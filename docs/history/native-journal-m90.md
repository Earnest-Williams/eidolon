# Eidolon M90: native Luau journal recovery

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md). This note describes the historical milestone.

Eidolon is an experimental x86-64 UEFI operating-system seed. The current
Q35 work joins a single-vCPU supervisor, ring-3 native Luau, a restartable
ring-3 storage service, NVMe, and the resident transactional EidolonFS. This
milestone builds on M89's in-kernel endpoint and does not move the filesystem
out of the supervisor.

## New

Build `make guest-native-journal`. The opt-in profile binds the journal
capability to the existing M46 lane A, rooted at `/work/a`. Supply an
EidolonFS image with this directory and `/system`. The default
`guest-native-source` profile retains its existing draft behavior.

```lua
local status, h = journal.open("events")
if status == "ok" then
    local outcome, size = journal.append(h, 42, "hello")
    if outcome == "retry" then
        outcome, size = journal.query(42)
    end
    print(outcome, size)
end
```

Operations return a status and a value (or nil on failure). Open returns a
handle; read accepts an optional offset and returns up to 160 bytes; append
accepts a 1–65535 request ID and 1–160 bytes, and returns the published size;
query returns the original receipt's size; close releases the handle. IDs
are scoped to the pinned lane namespace and survive reboot; do not reuse
them for different operations. A stale handle must be reopened. If a query
reports storage unavailable, do not treat that as absence. If it reports
absence after broker recovery, reopen the file and resend the same ID and
bytes only if storage history is known intact. After storage rollback, absence
can be a lost receipt; do not resend on that basis until storage lineage
provides a way to resolve it.

Luau and the broker do not share writable mailbox or stack mappings. Before
broker entry, the supervisor disables the Luau image and arena user mappings,
installs a separate high page table, and saves the Luau register/FPU/FS state.
Before resuming Luau it removes broker mappings and restores Luau's state.
The existing seed pool supplies Lua backing, NVMe DMA, and the two broker
slots with separate budgets and incarnation ID ranges. Caller path/operation
checks, receipt fingerprints, atomic publication, and recovery fences reuse
the standalone broker implementation. Test-only images inject timing points;
the normal image has no fixture commands.

## Verification and limits

`make MACHINE=pc-q35-7.2 check-guest-native-journal` runs on 512-byte and
4096-byte NVMe namespaces in QEMU. It checks broker replacement before and
after publication in a surviving Luau VM, eventual receipt visibility only
after a failed recovery fence clears, stale handles, identical retry,
changed-content refusal, exact payload and receipt export, and production
cold replay leaving the disk unchanged. This target is registered in
`check-release`. No physical hardware was tested.

Step 4's recovery behavior is demonstrated for this explicit journal
capability. The general `fs` draft/publish protocol is **not** moved to the
broker. The opt-in image refuses direct Luau draft mutations so they cannot
conflict with journal publication or mount recovery. Ordinary read and package
paths are not claimed as broker-routed. General storage migration remains
open. Step 5 still needs independent-host toolchain reproduction and a
project license choice.
