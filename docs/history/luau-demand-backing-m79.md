# M79: On-demand backing for native Luau

The optional `guest-native-demand` profile supplies physical pages as
the compiler and VM arenas grow. It preserves their contiguous virtual
ranges, 16 MiB and 4 MiB limits, and the existing first-fit allocator,
split/coalescing rules, and allocation accounting. The normal
`guest-native-source` profile still uses its original backing.

## What changed

- The seed finds one eligible 20 MiB run in the final UEFI conventional
  memory map. The run must be page-aligned, write-back-capable,
  non-runtime, and within the profile's 16 MiB–1 GiB identity range.
  The loader does not zero the run up front: it initializes a 10 KiB
  free list and claims actual frames as mapping requests arrive.
- Workers initially map 64 KiB per arena. An allocation extends the
  contiguous virtual prefix in 64 KiB increments, before writing a
  payload or splitting off a block header. The kernel validates an
  entire map request before taking frames, and the worker unwinds any
  mapped extension if a subsequent batch is refused. Permissions
  retain the original ring-3 write and no-execute policy.
- The compiler returns unused tail pages after an input, retaining the
  free-block header and any live spans. VM reset first closes the VM,
  returns the old suffix, then opens a fresh VM. No arena compaction or
  interior-hole decommit is attempted.
- After the one worker ends, including error and timeout exits, the
  resident runs on its host CR3, clears transient PTEs, scrubs the
  physical frames, and returns them to the free list. The diagnostic
  serial record counts resident frames before and after return.

## Measured on Q35

The eager control and the demand profile had the same arena accounting
for every M78 workload, on both NVMe sector sizes. Bytes below describe
actual demand-profile backing, not Luau's logical object sizes.

| Event | Compiler backing at end | VM backing at end |
| --- | ---: | ---: |
| Shell startup | 131,072 | 327,680 |
| After compiling 63,029 bytes of source | 131,072 | 393,216 |
| Retain 30,000 two-number tables | 131,072 | 3,538,944 |
| VM reset | 131,072 | 327,680 |

The compiler reached 3,538,944 backed bytes during the dense source
case, then returned its temporary suffix. The resident directly counted
960 physical pages (3.75 MiB) at the combined session peak and zero
after exit. A second worker started at the same baseline and recovered
after an ordinary memory-limit refusal. The loaded PE image footprint
fell from 50,151,424 B to 8,228,864 B, a reduction of 41,922,560 B, because
the anonymous backing arrays were removed. This is not a measurement
of emulator RSS.

## Scope and remaining work

This is a single-worker, single-vCPU Q35/OVMF experiment with PCID
disabled, a supervisor identity mapping, and no DMA into these frames.
The 20 MiB eligibility run is dedicated to this pool: returned pages
are available to the next worker, not yet to other subsystems. It is
not linked to M74–M77's ownership/delegation model. There is no claim
of SMP reclamation or firmware portability. Splitting the pool across
conventional extents and sharing it with other resident consumers
require a broader allocation policy and tests.

Reproduce with `make OUT=build-m56 MACHINE=pc-q35-7.2 check-guest-native-demand check-guest-native-source`.
See [verification](../../evidence/m79-luau-demand/verification.txt) and
[raw measurements](../../evidence/m79-luau-demand/measurements.json).
