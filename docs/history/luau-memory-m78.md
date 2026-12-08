# M78: native Luau memory baseline

The diagnostic profile runs the same pinned native Luau compiler and
interpreter, with the same arena implementation and mapping sizes.
It never connects Luau to the prototype frame pool. The counters and
resident-console workflow are opt-in through `guest-native-memory`;
the ordinary native source profile does not recognize `:mem`.

## Results

Bytes. Both 512-byte and 4,096-byte NVMe sector profiles produced the
same numbers on Q35 (one vCPU, TCG, 512 MiB guest memory).

| Measurement window | Compiler/C arena peak | Compiler/C end | VM arena peak | VM end |
| --- | ---: | ---: | ---: | ---: |
| Worker and shell startup | 75,936 | 75,936 | 272,208 | 272,208 |
| Small expression | 91,664 | 75,936 | 321,408 | 321,408 |
| Dense stored source, 63,029 B | 3,035,008 | 75,936 | 374,160 | 374,160 |
| Retain 30,000 tables with two numbers each | 95,344 | 75,936 | 3,469,744 | 3,469,744 |
| Reset the VM | 75,936 | 75,936 | 3,469,744 | 272,208 |
| Syntax rejection at the end of similarly dense source | 1,982,976 | 75,936 | 272,208 | 272,208 |
| Small evaluation after syntax rejection | 91,664 | 75,936 | 321,408 | 321,408 |

The compiler arena was mapped at **16 MiB** and the VM arena at **4 MiB**
before those workloads began. The dense compiler job used about 18% of
its arena; the retained tables used about 83% of theirs. At that point
the VM had 724,368 free payload bytes but its largest free span was
665,936 B. Reset lowered the VM allocation charge, not its mapped capacity.

## What is counted

- `:mem` reports the preceding input window (or startup), without
  allocating. It is a diagnostic console command, not callable from Luau.
  Continuation lines belong to the same window. The VM reset window
  includes its entry charge, so the peak is not the post-reset live count.
- Arena live charge includes allocated block headers and rounded block
  capacity. It is not Luau's logical object size. Moving reallocations
  count both live blocks while they coexist. `headers`, free payload
  and largest free span describe the end of a window, not its peak.
- The compiler/C arena covers parsing, compilation, temporary bytecode,
  and native C/C++ runtime allocations. The late syntax error is a
  parser-heavy observation, not a pure parser peak isolated from runtime
  overhead. Native stack peak and touched physical pages were not measured.

## Seed backing and metadata, separately

The current runtime statically declares **40 MiB** of anonymous backing
(24 MiB low, 16 MiB high), including the **20 MiB** mapped to the two
arenas. Do not add the arena capacity to the 40 MiB again. In addition,
the runtime reserves a 4 MiB ELF staging region and a 1 MiB guest stack.
Runtime-window page tables consume 96 KiB; the seed's top-level and
bootstrap paging arrays contribute another 32 KiB. The mailbox and trap
stack account for another 8 KiB and 16 KiB respectively. These are
layout sizes, not estimates of external process RSS or a complete
per-subsystem accounting of the seed. The diagnostic EFI PE image size,
including its virtual zero-filled section, was 50,151,424 B, not the sum
of live Luau allocations.

## Decision

Keep the allocator and its current limits for now. The best first
candidate is replacing the fixed anonymous backing with pages supplied
on demand while preserving each arena's contiguous virtual range.
That can reduce up-front backing without rewriting Luau's allocator.
Measure package startup, repeated sessions and capacity refusal before
setting any smaller limit, and count resident backing separately from
mere page-table changes. Unmapping a PTE alone would not release a
statically reserved buffer.

Reproduce with `make OUT=build-m56 MACHINE=pc-q35-7.2 check-guest-native-memory check-guest-native-source`
using the pinned native toolchain and Q35 firmware. See the
[verification output](../../evidence/m78-luau-memory/verification.txt)
and [raw measurements](../../evidence/m78-luau-memory/measurements.json).
