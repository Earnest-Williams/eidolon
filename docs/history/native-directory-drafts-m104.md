# M104: Directory grants and atomic drafts

The native controller can run `eid-cap-dir /work/project` to grant one
existing directory on a writable random-ID volume. The worker receives
one boot-local handle from `fs.granted()`. This launch has no ordinary
path API, package source access, journal, or other worker file grant.

```luau
local dir = fs.granted()
fs.dir_create(dir, "new.txt", "a new file")
fs.dir_replace(dir, "notes.txt", "replace the whole file")
fs.dir_rename(dir, "inbox/a.txt", "archive/a.txt")
fs.dir_seal(dir)
```

The controller publishes with `commit ID` (or `commit ID@LINEAGE` when
the lineage protocol requires it). Before commit, all operations are
staged in resident memory. `fs.dir_read(dir, name[, offset[, count]])`
reads the last committed version, not staged changes. The worker can
close the handle with `fs.close_cap(dir)`, which discards its draft even
after seal. An unsealed draft or a worker fault is also discarded.
An allocation failure disqualifies this worker even if Luau catches it
or the operator uses `:reset`. Exit and launch a fresh worker to publish.

- Every operand is a canonical, nonempty relative name; absolute names,
  empty components, dot/dot-dot, NUL, backslash and unsupported bytes
  are refused. Both rename operands are checked. Intermediate directories
  must already exist inside the grant. This slice does not create or rename
  directories, follow symlinks, edit multiply linked objects, overwrite a
  rename destination, or delegate or persist a grant.
- The resident records the directory's binding, object ID, volume, root,
  lineage and grant generation. It refuses to publish a draft that could
  be redirected by a replacement, a move or any intervening generation.
  An already committed exact replay is answered by its original receipt,
  not by applying the operations in the newer view.
- A draft carries up to eight operations, each with at most 4 KiB of data.
  Operations execute in order in one RAM overlay. The resident adds the
  receipt to that same overlay before publishing one root. A refused
  operation, capacity failure or stop before root publication cannot publish
  a prefix. Edit refusals name the one-based edit and reason; a data-space
  refusal reports that the batch and receipt could not both fit. The receipt binds the grant identity and binding plus the exact
  ordered operations and payloads. Changing either rename operand, order,
  payload, or grant under a committed ID yields a conflict.
- On a lost reply, query the original `receipt ID[@LINEAGE]`. Do not invent
  a new ID to retry an unknown result. The M103 lineage and receipt-retention
  limits still apply.

`make check-guest-directory-drafts` boots Q35 with 512-byte and 4 KiB
NVMe sectors. The test stops the broker at the durability fence before
publishing the new root and verifies there is no receipt or partial draft.
It also kills the broker after root publication but before reply, recovers
the original receipt after replacement and cold boot, and checks through an
independent disk inspector that replay adds no generation or receipt.
It tests refused traversal, missing or replaced bindings, and controller-only
publication. These are emulated tests, not physical hardware qualification.
