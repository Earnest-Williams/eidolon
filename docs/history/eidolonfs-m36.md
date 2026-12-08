# M36: Durable pins and exact OS/filesystem boot pairs

```sh
make OUT=build-m36 check-bootfs
python3 tools/check_bootfs.py --machine pc-q35-7.2 --build-dir build-m36 --only watchdog
python3 tools/inspect_efs.py image.raw --generation 1 \
  --extract /system/boot.eidb --output pinned.eidb
```

## Durable retention

Pin-enabled EidolonFS v2 volumes retain **four write-once archival roots**
in addition to the rolling live/recovery roots. Pins copy metadata, not file
payloads. Both the usual dirty-page allocator and the streaming allocator
exclude any blocks reached by a valid archived root. Open version handles
can also read archived generations. Unrelated transactions can keep moving
the head without retiring these versions.

The `--pins` formatter option reserves a 64-block tail area before the final
superblock and sets incompatible feature bit 0. Older writers must refuse
these images; ordinary M35 images remain readable and writable without
migration. Do not toggle the feature on an existing image: existing data
may occupy the tail. The format has four 16-block slots, each containing
two descriptor copies followed by one ordinary 14-block metadata bank.

1. Copy the current tree to a vacant archival bank. Flush it and read it
   back with the normal parser.
2. Hash its wire bytes by starting with 32 zero bytes, then computing
   SHA-256(previous digest || 4 KiB page) for the root, the used extent
   pages in ascending order, then the used leaf pages in ascending order.
3. Write and flush the first descriptor, then the second. The descriptor
   is a 4 KiB `EFSPIN01` record with CRC32C at offset 4092 and zero padding:
   u32 slot at 8, u64 generation at 16, u64 archival root block at 24,
   16-byte UUID at 32, 32-byte digest at 48.
4. After a crash, either complete descriptor is enough to recover the
   pin, provided the archived tree validates. If both descriptors are
   blank, unreferenced partial work is ignored. When no trustworthy
   descriptor/tree can be recovered from a nonblank slot, or a trusted
   pin is newer than the recovered live head, the volume disables writes.
   This prevents reclamation when ownership might be uncertain. Valid
   independently addressed pins remain usable.

The digest binds the exact metadata tree and allocation, not the contents
of arbitrary files. The boot contract separately verifies the full bytes
and length of the required software capsule. It is integrity validation
for a trusted test upgrade, not signature verification or secure boot.

**Retention policy:** one pin per generation, exactly four slots, no
unpinner, no pin recycling. A power cut after pin publication but before
boot authorization can leave an orphan occupying a slot. Full capacity
fails before publishing an upgrade, and ambiguous ownership is never
resolved by guessing. A writable boot-aware retirement facility is
deliberately not included.

## Boot-state coordination

The dedicated M36 Q35 profile uses two namespaces on an emulated NVMe
controller: a 512-byte journal/image namespace and a separate EidolonFS
namespace (512-byte or 4 KiB logical blocks). Disk and filesystem
identification are separate. UEFI verifies the filesystem using a
read-only firmware adapter; after exit, the child kernel verifies and
reads it again using the native NVMe driver.

- The baseline is provisioned as a pinned bootable pair. The integration
  harness supplies a second kernel in the inactive slot with its expected
  digest. There are distinct baseline and candidate EFI builds.
- The baseline kernel consumes its one-shot request, prepares the
  candidate capsule on EidolonFS, publishes and verifies the pin, and
  advances the live filesystem past both archived roots. Only then does
  it flush the candidate binding sector and publish **Pending** to the boot
  journal. It does not assume “latest filesystem” is the candidate.
- The hashed binding sector contains the OS generation, `EIDPAIR1`,
  volume UUID, pinned generation, archived metadata digest, required
  capsule SHA-256 and exact byte count. The existing trial record hashes
  this sector and the PE image. UEFI refuses a missing/mismatched storage
  binding or duplicate UUID. A successful validation does not authorize a
  trial if a durable **Spent** record could not be written.
- The kernel rechecks the selected binding after `ExitBootServices` and
  runs the required portable capsule loaded **from the archived version**.
  Only then can it persist health for that exact image/state/attempt. An
  unhealthy trial lets the watchdog reset the guest. The next selection
  rolls back to the old OS and its old storage revision even when the live
  head is newer. Promotion installs the new exact pair instead.
- The old pair is a recovery pair for a failed *trial*. There is no
  automatically selected older boot image after corruption of an already
  promoted pair. Confirmed corruption fails closed.

## Evidence

The host model tests four durable revisions across 70 later ordinary and
streamed transactions, quota, exact digest lookup and 24 interruption/fault
points in pin writes and flushes. It verifies recovery with one bad
descriptor and write quarantine with two. The QEMU matrix includes normal
promotion on both geometries, watchdog rollback, cuts before archive
publication and around boot-journal publication, malformed journal,
mismatched UUID/root/capsule, full-catalog refusal, and real post-cut corruption of an archive
tree or capsule before launch. Cases cold-reboot without relying on the
previous VM's firmware variables. The independent host inspector checks
live generation, pin hashes, fallback/quarantine, and exports the actual
selected capsule. This is emulation and fault modeling, not a claim about
physical devices or power-loss protection.

## Image size

Each trial kernel must fit one 64 KiB slot ([boot trial](../boot-trial.md)).
The kernels are built with per-function and per-object sections, so the
linker drops the EidolonFS and shared code they never call, and with
`-Oz`. That took them from about 58–60 KB to 28–37 KB without changing any
code path, leaving room for later boot-path features such as timestamps.
The flags apply only to these kernels; every other image is byte-identical.
