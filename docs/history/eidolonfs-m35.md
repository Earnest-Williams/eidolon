# M35: EidolonFS v2, version handles and scoped streaming

Build and verify:

```sh
make OUT=build-m35 check-efs
python3 tools/inspect_efs.py an-image.raw
python3 tools/inspect_efs.py an-image.raw --generation 2 \
  --extract /work/checkpoint --output checkpoint.bin
```

## Storage

EidolonFS v2 replaces the six inline extent records per entry with a shared
table of up to 2,048 extents per generation. A single file can use the whole
table; adjacent logical/physical runs coalesce. A regression writes an
ordinary contiguous 300-page file, edits alternating pages across revisions,
cold-mounts a 300-extent file, and verifies every byte. This is still bounded
by the shared metadata budget, not an unlimited tree. The published draft
index is rebuilt, and read lookup of extents is binary search. The model does
not assert that this layout is faster on physical devices.

The normal dirty-page cap remains 64. The aligned data arena is exactly 256 KiB
and bookkeeping takes 5 KiB; it no longer pads each descriptor to 8 KiB. There
are still 84 names and 71 ASCII bytes per path. Names are case-sensitive with
no normalization, no '.' or '..' segments, and no Unicode support in this
revision. Exact replace and resize have distinct semantics from offset writes.
Resize followed by regrowth cannot expose stale bytes. Untouched transaction
close does not touch storage; an explicit checkpoint advances the generation
and may retire old references. An operation that actually wrote identical
bytes still counts as touched. The FS returns structured limit and I/O stage
details; the worker IPC reply can carry this record alongside its result code.
If final publication is uncertain, remount before retry and compare the
reported target generation. Diagnostics report only what the backend knows;
the synchronous adapter does not distinguish all controller timeout causes.

### Version 2 wire differences

- Superblocks are still blocks 0 / last with CRC32C covering bytes 0–4091.
  Marker/version: `EIDFS002`/2. Offsets 40/48/56 hold 64-bit compatible,
  read-only-compatible, and incompatible feature masks; offset 64 holds the
  16-byte nonzero UUID. Offsets 80–4091 are reserved zero. Compatible unknown
  bits are preserved; unknown read-only-compatible bits disable writes when
  either accepted bank requires them; a recognizable unsupported format or
  incompatible mask prevents mount rather than allowing an unsafe downgrade.
- Banks occupy blocks 1–14 and 15–28. Data starts at 29. Each bank contains
  one `EFSROOT2` page, up to four `EFSLEAF2` pages at offsets 1–4, and up to
  nine `EFSEXT02` extent pages at offsets 5–13. All records retain the 4 KiB
  CRC/generation discipline. Root offset 24 gives the extent count. Extent
  pages hold up to 253 (u32 logical, u32 count, u64 physical) tuples after the
  32-byte header. The 192-byte leaf records store count at offset 84 and a
  shared-table index at 88. Paths tile the packed extent table in order.
- Writable native mounts require v2. The independent inspector reads both
  v1 and v2, explains each bank and selection, reports holes/runs and blocks
  retained only by the older generation, and extracts without overwriting
  a destination. There is no automatic/in-place migration; preserve an
  old image, export and verify into a newly formatted volume. The fixture
  NVMe path filters by an expected UUID, not namespace number. A valid,
  different-UUID volume is tested as a decoy; two matches are refused.

## Service boundary

`efs_service.h` provides typed transaction, version, and object references.
They are scoped to the service instance and transport-authenticated session.
Numbers are not secret bearer credentials. A trusted grant binds one owner to
one directory. Closing a view invalidates its object references; disconnect
revokes all references and aborts the owner's outstanding transaction.
Tokens are not reused across an in-process rebind. No session survives service
restart. Published versions are read-only, and an open version pins its
metadata and data. Publishing refuses with `ES_PINNED` if an older open view
would be retired. Readers never receive mount pointers or disk offsets.

Streaming is a separate granted right. An authorized session may construct
one sequential object up to 16 MiB per draft, with only one additional 4 KiB
buffer. It reserves contiguous unreferenced blocks before consuming input;
this can fail because of physical fragmentation even if total free blocks
suffice. Staging writes to disk but does not publish the namespace. Closing a
complete stream attaches it to the RAM draft; sealing freezes the entire
draft including its open object capabilities. Only the trusted control plane
can approve publication of the specific sealed transaction. Aborting or a
worker death can leave abandoned bytes on the medium, eligible for reuse and
unreachable through FS names. That is not secure deletion; RAM-only edits
still write nothing on discard.

The host profile runs a separate worker process talking over a Unix socket
with no disk descriptor. The same scoped request workload runs inside the
QEMU guest against native NVMe as a fixture, not as a protected guest process
or Luau runtime. The IPC packet is same-ABI and local only. It does not yet
provide untrusted native execution, CPU or network isolation, a general
process manager, or authenticated cross-machine transport.

## Next durability boundary: durable pins + boot-state coordination

M35 retains two recoverable disk roots. A live reader can prevent one from
being retired, but its pin does not survive reboot, and more than two readable
generations are not implemented. The M22/M33 boot-state mechanism remains
independent. Do not use a RAM handle, just a generation number, or "whatever
currently mounts" as a boot pair.

The planned contract is for a durable, quota-limited pin record to name an
immutable storage revision with a volume UUID, generation, and verified root
or manifest digest. The boot selector's durable candidate record then binds
the candidate image to that exact already-persisted storage revision.

1. Fully write, verify, flush, and pin the candidate storage revision. Do not
   allow its last reference to be reclaimed while boot can name it.
2. Atomically write Pending(candidate image, pinned storage identity,
   previous confirmed pair) to the boot selector's durable journal. The cut
   between steps 1 and 2 leaves an orphan pin, not a partially updated boot.
3. Boot only the pair named by the record, validate exact storage identity
   and required software, then mark that same pair Confirmed. On broken
   health, fall back to the previous confirmed pair with its version pinned.
4. Retire pins only after resolving every pending record that could reach
   them. Test crash, replay, stale pin, full catalog, mismatched UUID/digest,
   and boot watchdog recovery together.

This sequence and its policy are documented, not wired to the EFI selector
in M35. Durable multi-generation retention and paired boot authorization are
one next integration, not a reason to weaken the existing recovery rules.
