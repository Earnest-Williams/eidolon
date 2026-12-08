# Native broker file capabilities

A stable EidolonFS object ID identifies a file. Knowing it grants no
permission. The controller can start a restricted native Luau session
with one resident grant:

```text
eidolon> eid-cap /work/example
luau> local file = fs.granted(); print(fs.stat_cap(file).size)
luau> print(fs.read_cap(fs.granted(), 0, 4096))
luau> fs.close_cap(fs.granted())
luau> :quit
```

The file must exist in the committed view of a random-ID volume. A
read-only grant may name any such file, including system files such as the
package store or the receipt ledger: the trusted controller chooses what to
show. The controller resolves the path once. The resident then keeps the file ID,
volume UUID, root ID and a minimum generation. Later lookups inspect the
object table, not bindings. Renames and aliases do not retarget a grant.
Removing the last binding makes it stale, even if another object takes
the old name. Quarantined mounts, mismatched volume or root, and generations
older than the grant are refused. This is not general rollback protection.

The Luau value is an opaque, boot-local reference scoped to one worker
incarnation, not a transferable credential or an object ID. The worker has
no ambient path, package, journal or namespace authority. The grant stays
in the resident across broker replacement, and the broker gate still
fences storage. Reads and writes are bounded to 4096 bytes per call.

## Object-bound writes and receipts

```text
eidolon> eid-cap-rw /work/example
luau> file = fs.granted()
luau> fs.write_at_cap(file, 0, "new prefix")
luau> fs.seal_cap(file)
luau> :quit
eidolon> commit 42
eidolon> receipt 42
```

`eid-cap` stays read-only. `eid-cap-rw` explicitly grants one existing file
named under `/work` on writable storage; it never grants a directory or
allows creation. The `/work` rule is checked once, by name, when the grant is
issued. Like the rest of the grant, the write then follows the object, not
its name: if the controller later renames the file out of `/work` or links
it elsewhere, a sealed write still publishes to it. Package and object
commands refuse while a sealed write is pending, so only a deliberate
controller action can do that. The one object refused by identity, both at
grant time and again at publication, is whatever is currently bound as the
system receipt ledger.
A session can stage exactly one replacement (`fs.write_cap`, including
empty content) or nonempty offset write (`fs.write_at_cap`). Reads and stat
continue to see committed data. The offset write patches the same object's
current bytes at publication. This is not a compare-and-swap on old content.

A normal exit with a sealed mutation hands it to the controller. An unsealed
exit, worker fault, or closing the capability before exit discards staging.
The worker cannot publish or access the ledger. Controller `discard` drops the
sealed mutation; only controller `commit` can publish it. The resident
revalidates the stable target and stages the data and receipt in the same
filesystem transaction. Neither the write nor receipt publishes on its own.

A receipt digest binds volume UUID, root ID, object ID, operation, offset,
length and bytes. It does not bind the path, handle or grant generation.
After a lost reply, use `receipt ID` to recover the original publication
generation. If an authorized controller instead stages the same operation
for the same object and retries the same ID, the old receipt is returned
without writing again. Reusing the ID with a different object or mutation
is a conflict. Existing receipt retention and high-water rules still apply.
There is no disk-format change or durable capability grant.

Plain `eid` remains the legacy path-based compatibility workflow.
This single-file interface has no creation or directory operations. For
scoped creation, renaming and multi-file publication, see
[M104 directory grants](history/native-directory-drafts-m104.md). Neither grant
is delegable or durable.

Run `make check-efs-host check-guest-file-capabilities`. Host tests cover
identity-bound reads and writes across renamed and rebound paths,
aliases and remount, including rejection after final unlink. The Q35 test
covers the restricted grants on 512-byte and 4096-byte disks. The 512-byte
test also injects publication faults, checks receipt replay across
broker replacement and a rename/rebind, and refuses a retry targeting the
replacement object.
