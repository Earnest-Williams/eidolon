# Restore points and standing approval

The resident Q35 image tracks publications on stable-ID volumes created
with [`tools/mkefs.py --recycle-pins`](../tools/mkefs.py). Untracked
volumes keep their existing behavior; they cannot authorize unattended
publication. Tracking saves a pin of the current root before publishing
a change to `/work` and records the predecessor and actor in the new root.
Conversation and settings saves carry the latest work record forward without
consuming a slot. Four pin slots are shared with explicit pins, which the
controller never retires automatically. If a free slot is needed,
the oldest eligible history pin goes first. The source of an active
undo and the two live banks are protected. If no history slot can be
reclaimed, publication is refused.

`history` shows recent generation numbers (decimal), predecessor,
actor, and whether the restore point is still available. Controller
maintenance is attributed to `controller`; standing approval records
`resident:PROFILE`. `undo GEN` restores the entire `/work` subtree
from immediately before publication GEN, not just the file that GEN
changed. **It does not roll back anything outside `/work`.** Later
conversations, settings, job recipes and filesystem receipts stay put.
An undo is itself a publication and gets its own restore point.
Restore points are not backups; a volume can outgrow them.

Live work objects keep their identities. Reintroduced objects that
were removed get fresh identities, so stale capabilities cannot
spring back to life. The restore is refused if it would copy a live
work identity now bound outside `/work`, or if the combined tree
exceeds the filesystem's limits. Undo does not restore old grants or
resume an old process.

## Standing approval

At the controller console:

```text
set sandbox helper publish.unasked /work/generated/*
settings sandbox helper
start --resident --profile helper --grant conversation,write:/work/generated/result /work/writer
history
undo GEN
unset sandbox helper publish.unasked
```

The optional pattern is either one exact file under `/work` or a
trailing `/*` matching one immediate child of that directory. It
doesn't match descendants, split across path components, or expand
in the shell. The default is off. The resident still needs its own
explicit write grant to one existing, singly bound file and a
conversation grant. The setting is checked when the resident asks
to publish, not cached at launch. Unsetting it takes effect for
already-running residents as well. A resident with a write grant
cannot be a kept job.

A native program opens its conversation, stages a replacement using
the existing write handle, then invokes `GU_PUBLISH_DRAFT` (45)
with no operands. The call acts on that draft; a normal exit alone
does not publish it. A matching replacement and a controller-authored
`publication` conversation entry commit together. An unreadable or
full conversation prevents both, and the program can tell refusal
from an unknown result after storage loss. On unknown, inspect
`history` and the conversation before retrying.

A draft outside the policy, or a write-at rather than a replacement,
takes the normal controller path: the guest reports it as pending
and the console must `commit` or `discard` it. There is one such
pending slot. A generation or binding change between staging and
submission, or before manual approval, makes the proposal stale.
A conversation entry, model reply, or tool result cannot grant or
act as approval.

Run `make check-guest-restore` for the two Q35 sector profiles and
`make check-efs-host` for cut-point fault injection and pin tests.

## On-disk records

An EFS2 root with incompatibility bit 128 sets root-header flag 0x400.
At bytes 408–419 it stores the predecessor (little-endian u64) and
actor (little-endian u32: controller 1, resident 2, undo 3).
Bytes 420–444 hold the resident's NUL-padded profile and are zero
for controller publications. The predecessor is exactly one less
than the work publication generation, which may precede the containing root. A recyclable pin descriptor uses a
little-endian u32 at bytes 12–15 to distinguish history-managed
(1) from explicit (0) pins; both mirrors and tombstones carry it.
The independent inspector checks the records and their consistency
with the mounted generations.
