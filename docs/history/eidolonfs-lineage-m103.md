# M103: Storage lineage and receipt recovery

A generation orders publications inside an image. It does not tell a
returning client whether an older request belongs to the current history.
A receipt is now resolved by its original lineage and request ID, and by
the original namespace for a broker lane.

## Recovery and disk format

A fresh or normally reopened volume starts in **L0**, represented by
16 zero bytes. When mount detects a possibly lost newer publication,
the surviving data remains readable. The active lineage cannot authorize
a new operation until the kernel draws a new nonzero 128-bit value from
its trusted entropy provider. The token remains pending in RAM until a
touched commit publishes it; an untouched commit does not publish it.
With no trusted entropy the draw and the publication are refused.
Explicit acceptance of a quarantined survivor uses this same path.
If the lost publication's superblock and matching root header are still
valid, its token is also rejected during the draw. This does not recover
tokens whose headers are damaged or histories no longer on the medium.

Feature bit 64 in the superblock must agree with root flag 0x200. The
root stores the token at byte 384 and its first published generation,
little-endian, at byte 400. Adjacent valid banks cannot lose the bit.
A new token must begin at the newer bank's generation; an unchanged
token must retain its original start. Pre-lineage pins remain readable.
The host inspector validates these rules; `efs-recover` uses kernel
`getrandom` and reports the token after publication. Boot-history staging
checks the mount, pin capacity and any required entropy before
consuming the one-shot attempt. It also checks both copy-on-write data
blocks and counter headroom for three filesystem generations, three
boot-journal records and a new attempt ID. The pin and checkpoint need
only reserved metadata. A refusal
during these checks leaves the confirmed boot running and the request
intact for a later boot. Once the attempt is armed, its marker is durable
before the first staging write, so an interruption does not retry it.

## Native drafts and receipts

- `lineage` reports the current token and its starting generation
  (`since=0` if unpublished).
- `receipt ID@TOKEN` queries that exact operation. A surviving match is
  committed; a conflicting digest is failed. Missing in the current
  lineage is failed unless retired. Missing in another lineage, retired
  and unreadable receipts remain unknown. Do not resend an unknown
  operation in a fresh lineage.
- `commit ID@TOKEN` only publishes in the current lineage. An older token
  can resolve a surviving exact receipt, but cannot publish. Once the
  volume changes lineage, bare explicit IDs are refused. Bare `commit`
  still assigns a new ID. A new ID must exceed the highest retained ID,
  including IDs in older lineages.
- Native drafts and file targets record their lineage when opened.
  Sealing cannot rebind them. Stale drafts and targets cannot publish.
  C storage-service handles expire on remount, even if its next
  publication reuses the same generation number. The next begin retires
  any stale writer reservation without discarding work on the new mount.

Native ledgers write `EIDNFS3` (72-byte records, up to 64). Earlier versions
decode as L0; v1 timestamps decode as unknown.

## Broker sessions

A new client must use `fresh` or `resume TOKEN` before append or query.
`fresh` declares there are no earlier outstanding requests and returns
the current token. `scope` reports the session's token, if bound. Lane
tokens append a dot and 16 hexadecimal namespace digits to the lineage.
Counter and single-file tokens contain the lineage alone. A token never
changes the lane assigned by the resident.

Resuming a current scope allows normal use. Resuming an earlier scope
allows receipt lookup and exact replay of a surviving append result but
never a new write. A missing historical receipt or a nonmatching
historical append returns `resync`, not permission to retry. A closed
namespace in the current lineage may still return `absent` for an unused
ID. A broker replacement ends the implementation's handle epoch; a
remount that changes lineage also prevents a bound old scope from writing.
If the remounted namespace registry differs from the broker's last fenced
view, the broker instead stays offline for that boot. Reboot to reload
the registry, then resume explicitly; do not retry on an unknown result.
`:new` advances the namespace and creates an unbound client. `:restart`
also starts unbound; it never selects a scope.

The opt-in journal offers `journal.fresh()` (status, token),
`journal.resume(token)` (status) and `journal.scope()` (token or nil).
The default native filesystem continues to use controller receipts, not
the opt-in journal.

Lane, single-file and counter ledgers now write `EIDBFS4`, `EIDBFS3`, and
`EIDBRK2`, respectively, with a 16-byte lineage suffix on each record.
Earlier ledgers read as L0. The durable namespace registry is unchanged.

## Limits and verification

This detects loss evidenced by the resident filesystem. A wholly restored
older image or media silently discarding acknowledged writes may contain
no evidence of the missing history. This feature does not detect that
case or authorize retry of an unknown operation. There is no physical
drive qualification or compatibility commitment.

Host tests cover receipts, stale drafts, and recovery publication. Q35
tests use both sector sizes and exercise reused IDs, historical scopes,
lost acknowledgements and cold reopen. Journal tests also remount within
a live Luau session using a test-only damaged-root view and check that
the bound scope becomes query-only without writing to the disk. See the [release register](../release-register.json).
