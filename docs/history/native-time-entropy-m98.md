# M98: Kernel time, entropy and random-ID volumes inside Eidolon

[Project status](../../PROJECT-STATUS.md) · [Namespace prototype](../eidolonfs-namespace-prototype.md) · [Future systems plan, section 7](../future-systems-plan.md#7-clock-and-timestamps-m)

Before this milestone the native kernel had no clock and no entropy. Budgets
counted APIC ticks, Luau's internal timers read the raw TSC, and nothing knew
the date. Random-ID EidolonFS volumes could be built and read, but nothing
inside Eidolon could create an object on one, because creation needs fresh
random identities and no source was bound. M98 adds both, and connects them to
storage, the controller console and native Luau.

All of this is in the default native image (`guest-native-source`) and the
other native images built from the same kernel.

## Entropy

`src/entropy.c` is a small kernel entropy source:

- **Hardware first, nothing else.** CPUID selects RDSEED, then RDRAND. If
  RDSEED is present but stays empty through the startup test (it can under
  contention), RDRAND is used instead; if RDSEED fails a health test, it is
  not, because both instructions draw from the same hardware. A CPU with
  neither has no source. There is no fallback to the TSC, a counter or
  a stored seed: the namespace design requires entropy that does not rewind
  with a disk image or a machine snapshot, and only fresh hardware samples
  give that.
- **Health tests on every sample** (NIST SP 800-90B, section 4.4):
  - a repetition count test on 64-bit samples, which also refuses all-zero
    and all-ones words, the known stuck-at signatures (some AMD processors
    have returned all ones from RDRAND after resume);
  - an adaptive proportion test over 512-byte windows, assuming 6 bits of
    min-entropy per byte (cutoff 26).

  A 1,024-sample startup test runs first. Any health failure *latches*: the
  source stays refused for the rest of the boot.
- **Temporary emptiness is not failure.** RDSEED and RDRAND may report no
  data. Each sample is retried (1,024 times for RDSEED, ten for RDRAND); if
  the source is still empty, that request fails without latching.
- **Conditioning.** Each 32-byte output block is SHA-256 over a fixed tag, a
  block counter and eight raw samples (512 input bits per 256 output bits).
  On any failure the whole output buffer is zeroed; partial output is never
  returned.

The kernel binds the source to EidolonFS with `efs_set_entropy` after every
successful mount, including the broker's remounts. An absent or unhealthy
source is not bound, so random-ID creation reports `EFS_UNSUPPORTED` instead
of drawing from it.

## Clocks

`src/clock.c` provides two clocks with different promises:

- **Monotonic:** nanoseconds since boot, from the TSC. Its frequency is
  measured against the PIT's fixed 1.193182 MHz input with five 50 ms
  intervals. Interruptions only ever lengthen a measurement, so the estimate
  is the shortest interval that a second one confirms within 1%. Up to three
  rounds run; if none agree, the clock is reported unavailable rather than
  guessed. A PIT that never fires (some platforms gate it off) ends
  calibration after one bounded wait of 5e9 TSC ticks instead of fifteen. Scaling uses 32-bit fixed-point arithmetic without 128-bit
  division.
- **Wall:** UTC seconds since 1970. It is read once from the CMOS real-time
  clock, outside an update cycle and confirmed by two identical reads, then
  advanced by the monotonic clock. BCD and binary encodings, and 12- and
  24-hour modes, are decoded. The century register is the one the ACPI FADT
  names (its CENTURY field, read before UEFI boot services exit); on Q35 that
  is 0x32. Eidolon never guesses at a CMOS byte: if the FADT is missing,
  says there is no century register, or names an index outside 0x0e–0x7f, or
  if the register holds no valid century from 19 to 99, 20 is assumed and the
  boot report says so. An impossible date leaves wall time *unavailable*. Dates use signed
  64-bit seconds, so 2038 is not a limit.

Limits: accuracy is about one second, with no network time, leap-second
table or time zone. The boot report states whether CPUID promises an
invariant TSC; without one, frequency changes on real hardware can make the
monotonic clock drift. QEMU's TCG does not advertise one.

## What you can see and use

At boot:

```
EIDOLON_CLOCK tsc_hz=2099766687 invariant_tsc=0 century=rtc century_register=0x32 wall=2040-01-02T03:04:07Z unix=2209086247 monotonic_ns=2029164
EIDOLON_ENTROPY source=rdrand status=ok samples=1024
```

New controller commands, also listed by `help`:

| Command | Does |
| --- | --- |
| `time` | Prints UTC wall time, Unix seconds and monotonic nanoseconds. |
| `entropy` | Reports the source and its health, and prints a fresh 16-byte sample. |
| `namespace enable` | Converts the volume to random 128-bit identities and publishes the change. Fenced like package publication. It refuses with a worker draft pending, with storage unavailable, or with no healthy entropy source. Repeating it reports the existing root identity. The volume then becomes unreadable by builds older than the random-ID format. |
| `identity PATH` | Prints the committed object identity of a path on a random-ID volume. |

Native Luau now has the `os` library:

- `os.time()` returns Unix seconds, or `nil` when wall time is unavailable.
- `os.time(table)` converts a UTC table, so a date past 2038 works.
- `os.date` formats in the C locale. Local time is UTC, because Eidolon has
  no time zones yet: `%z` prints `+0000` and `%Z` prints `UTC`. `os.date`
  returns `nil` outside years 1–9999.
- `os.clock()` is seconds since boot on the monotonic clock. It is not
  processor time.
- `os.difftime` works as in standard Lua.

`math.random` is still Luau's non-cryptographic PCG32, but its seed now comes
from kernel entropy when a healthy source exists.

Package health checks get no `os` library, and the kernel refuses clock and
entropy calls from them. An install's outcome must not depend on when it
ran.

The VM's own `time`, `gmtime_r`, `strftime` and related calls are renamed at
compile time to Eidolon implementations. musl's versions would look for
time-zone files and make Linux system calls; the link map confirms that none
of them is linked.

## Verification

`make MACHINE=pc-q35-7.2 check-guest-native-time` (register check
`native-time`) runs:

- **Host tests.**
  - *Entropy:*
    - a 40,000-request run without a false alarm;
    - a known-answer test of the conditioning;
    - stuck, all-ones and all-zero sources;
    - a biased byte distribution;
    - retry limits;
    - startup failure;
    - latching and buffer wiping;
    - the host CPU's own instruction.
  - *Clock:*
    - every day from year 1 to 9999 against a naive calendar;
    - known Unix times, including 2038 and negative times;
    - RTC decoding in BCD and binary, 12- and 24-hour modes, with bad
      digits, impossible dates and a missing century;
    - 32-bit scaling checked against 128-bit arithmetic;
    - calibration with delayed and outlying samples.
- **Q35 clock.** Fixed RTC bases of 2024-02-29, 2040-01-02 and one crossing
  1999–2000 are each decoded and cross-checked against the host. The
  monotonic clock is compared with the host over 1.5 seconds. `os.date` output
  for every supported conversion matches the host's `strftime`. A health
  check sees no `os`.
- **Q35 entropy.**
  - The default CPU model uses RDRAND, and `-cpu max` uses RDSEED.
  - With RDRAND removed there is no source: `entropy` and `namespace enable`
    are refused and the disk stays byte-identical, while `math.random` and
    the clocks still work.
- **Q35 random-ID volumes,** on both 512-byte and 4096-byte sectors:
  - A legacy volume refuses `identity`. Then `namespace enable` publishes
    generation 2, and Luau creates a file through the broker.
  - The host inspector reads the same identities from the disk.
  - On a CPU without RDRAND, the identities survive reboot. Creating a new
    file is refused, but rewriting an existing one works and keeps its
    identity.
  - A cold boot keeps everything.
  - The two fresh volumes draw different root identities.

This is QEMU evidence on one host, not a real-hardware claim. In particular,
the entropy source's quality is the hardware's: the health tests detect
gross failures, not subtle bias.

## Not done

- Wall-clock correction and network time (section 9 of the plan).
- Timestamps on disk, receipts and logs (section 7, milestones 2 and 3).
- HPET, ACPI PM timer, UEFI `GetTime` and CPUID leaf 0x15 frequency.
- A Luau API for random bytes, and fs-level identity queries for workers:
  `identity` is a trusted controller command.
- Capability-based broker file operations, which build on these identities
  and are the roadmap's next step.
