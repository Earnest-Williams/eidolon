# M99: Timestamps in EidolonFS

[Project status](../../PROJECT-STATUS.md) · [Kernel time (M98)](native-time-entropy-m98.md) · [Future systems plan, section 7](../future-systems-plan.md#7-clock-and-timestamps-m)

EidolonFS can now record when things happened. A volume with the new
timestamps feature keeps a **created** and a **modified** time for every
object, and a **publication** time for every generation. This is milestone 2
of the clock-and-timestamps section of the plan, built on the kernel clocks
from M98.

Timestamps are a record, never an ordering source. Generations still decide
what is newer, and nothing compares wall times to choose between versions.
A wrong or reset real-time clock produces wrong dates, not wrong data.

## Semantics

- **One reading per publication.** Each commit reads the clock once. That
  reading is:
  - the generation's publication time;
  - the creation time of every object first published in it;
  - the modification time of every object whose contents it changed.

  A draft's times are therefore its publication times, not when each edit
  was typed. Inside a draft, `stat` shows the committed times, and objects
  created in the draft show unknown until it is published.
- **What counts as a content change:**
  - written pages;
  - a streamed write;
  - a size change, including truncation;
  - a replacement, even with identical bytes.

  Renames and links change no object time. An alias shares its object's
  times.
- **Unknown is explicit.** Time 0 means unknown. It is recorded when:
  - the writer has no clock bound;
  - the clock reports no valid date;
  - an object existed before timestamps were enabled.

  Nothing invents a time.
- **History comes from generations.** Only the latest created and modified
  times are stored per object. Earlier states, with their publication times,
  are in retained generations and pins. This settles the plan's open
  question about history in favour of latest times only.
- **UTC nanoseconds since 1970,** unsigned 64-bit, so dates up to 2554.
  Before 1970 is recorded as unknown. Time zones and display formats belong
  to display, never storage.

## Format

- **Superblock:** incompatible feature bit `0x10`. Builds without this
  milestone refuse such a volume rather than misreading it, and the host
  inspector reports an unknown bit as unsupported.
- **Root header:** bit `0x100` of the word at offset 28, alongside the
  namespace mode in its low byte, so archived pin trees describe
  themselves. The generation's publication time is at offset 376. The
  superblock bit and the root flag must agree, or that bank is invalid.
- **Records:**
  - Each object's first row holds created at offset 124 and modified at 132.
  - Alias rows must leave those 16 bytes zero.
  - The bytes between the namespace fields and offset 124, and from 140 to
    the end of the 192-byte row, must be zero.
  - These offsets are the same in legacy, sequential and random-ID modes.
- **No downgrade:** a newer bank may gain the feature over an older one, but
  never lose it. Mount and the inspector both refuse the volume if it does.

## Interfaces

- **EidolonFS:**
  - `efs_set_clock` binds a clock. Mount clears it, like the entropy
    source.
  - `efs_times_enable` turns the feature on in a root-scoped draft. It
    refuses without a clock that reports a time. Existing objects keep
    unknown times.
  - `efs_published` returns a generation's publication time.
  - `efs_stat` returns `created`, `modified` and `timed`.
- **Native kernel:**
  - It binds its calibrated wall clock after every mount, beside the
    entropy source.
  - `timestamps enable` turns the feature on for the volume. It is fenced
    like `namespace enable` and is idempotent.
  - `stat PATH` prints size, kind and times; `stat /` prints the current
    publication time.
- **Luau:** `fs.stat` adds `created` and `modified` as Unix seconds, and
  omits them when unknown.
- **Trial kernels:** the bootfs kernels publish generations while staging an
  update, so they stamp too. They read the real-time clock directly at each
  commit, with no TSC calibration. That gives a date to the second at no
  boot cost, and needs about 2.5 KB of their 64 KiB slot. The ACPI century
  index comes from the FADT as in the native kernel.
- **Host tools:**
  - `mkefs.build_image(..., times=NS)` formats a timed volume.
  - `inspect_efs` reports `published_ns`, `created_ns` and `modified_ns`.

## Verification

- **Host (`check-efs-host`):**
  - enabling needs a root draft and a working clock;
  - creation, writes, truncation and replacement each stamp the right
    object;
  - checkpoints stamp only the generation;
  - committing without a clock records unknown;
  - times survive remount, and earlier generations keep their own;
  - superblock and root flags must agree;
  - renames and links keep object times;
  - alias rows with times are rejected;
  - a downgrade is refused.

  The inspector cross-checks a C-written fixture, and rejects the same
  alias, downgrade and unknown-feature images.
- **Q35, native (`native-time`):**
  - timestamps are enabled inside Eidolon with the RTC set to 2031;
  - a new file is stamped then, and an old file stays unknown;
  - after a reboot with the RTC set to 2032, rewriting the old file stamps
    2032 and leaves its creation unknown;
  - `fs.stat` agrees, and the host inspector reads the same times from the
    disk.
- **Q35, trial kernels (`boot-history`, `promote-timed`):** on a timed
  volume, the bootfs kernel's own publications are checked by the host:
  - the generation's publication time is near host time;
  - the replaced package's modification time is near host time;
  - the package's creation time and the untouched file keep the format time.

## Not done

- Timestamps in receipts and logs (milestone 3).
- Correcting the wall clock (network time, section 9 of the plan).
- Access times, which would turn reads into writes.
