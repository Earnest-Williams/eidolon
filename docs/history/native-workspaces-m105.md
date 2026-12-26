# M105: boot-local copy-on-write workspaces

*Renamed on 26 December 2026: this is now a **working copy**. The commands are
`eid-working-copy` and `working-copy`, and the check is
`make check-guest-working-copies`. The text below keeps the old names.*

On the default native x86-64 image, run `eid-workspace /work/project` from
the resident controller. The directory must already exist on a writable
random-ID EidolonFS volume. The worker starts with one explicit grant. Its
first view is a snapshot of the selected directory, taken before the worker
runs. Its edits are private, and the published view remains unchanged until
the controller commits.

At the Luau prompt:

```lua
h = fs.granted()
fs.dir_create(h, "draft.txt", "proposed text")
print(fs.dir_read(h, "draft.txt"))
fs.dir_rename(h, "draft.txt", "review.txt")
fs.dir_seal(h)
```

A capability session cannot use the shell's `:commit`. Use `:quit` to
return the sealed draft to the controller, then `commit ID`
to publish or `discard` to drop it. After a lost reply use `receipt ID`
(with `@LINEAGE` when required); do not reconstruct a new transaction to
learn whether the original one succeeded. As in M104, the commit selects
all edits and the receipt in one filesystem root update. A changed live
generation or directory binding blocks any new publication from the old
base. Reusing an operation ID with the same edits on a different base
reports a conflict; querying that ID still returns its original receipt.
M104's `eid-cap-dir` command still reads the committed view.

The workspace keeps an immutable, mount-local root reference in the
resident reader-lease slot. Capturing it copies bounded root metadata,
not file data and not a disk pin. The allocator retains only the
extents of readable, single-binding files under the granted directory.
Other bindings remain in the snapshot metadata to check name kinds and alias
counts, but their old payloads need not remain alive.
The resident keeps at most eight edits of at most 4 KiB each. Creates and
whole-file replacements supply private bytes; renames move a name without
copying its base payload. Reads resolve the staged name first, then fall
back to the retained extents. Directories are not staged or renamed here.

An unsealed exit, grant close, worker failure (including caught OOM),
controller discard, or resolved publication ends the workspace. A remount
or uncertain media publication invalidates its snapshot; an old lease ID
cannot revive it. RAM-only edits are lost on cold restart. The controller can explicitly
[save a sealed batch](../native-working-copy-checkpoints.md) to survive a reboot.
No persistent scratch space, durable pre-action restore point, concurrent workspaces,
general Agentmode/Usermode namespace split, or shared memory mapping is
claimed. Those need separate lifetime, retention and revocation rules.

`make check-guest-workspaces` exercises both 512-byte and 4 KiB NVMe sectors
on Q35. The host test also rotates the original live root out and keeps
allocating while the snapshot holds the old bytes.
