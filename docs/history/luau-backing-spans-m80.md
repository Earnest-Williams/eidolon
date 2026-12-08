# M80: Discontiguous Luau backing

The optional Q35 demand pool no longer needs one physically contiguous
20 MiB run. It can select the same total from several eligible final
UEFI conventional-memory descriptors, while each Luau arena still sees
a contiguous virtual range. Limits, allocation behavior and reclaim
ordering stay as in M79.

## Resident changes

- Scan the version-one firmware memory map with its actual descriptor
  stride. Clip eligible write-back conventional ranges to 16 MiB–1 GiB.
  Verify descriptor bounds and arithmetic and refuse any overlap with
  an eligible candidate, including overlap from a reserved descriptor.
  Firmware descriptors need not be sorted.
- Plan up to 32 spans before committing any pool metadata. If the plan
  cannot fill the 5,120-frame capacity within that bound, refuse without
  publishing partial state. Physical addresses and free-list indices
  translate through this compact immutable table. On return, the
  resident checks the physical address belongs to the pool and the
  index is currently issued before clearing the PTE, scrubbing and
  returning that frame.
- Physical frames are claimed only on demand. Accounting, exact
  arena limits, and startup backing remain unchanged. The ordinary
  non-demand native Luau profile does not use the span planner.

## Evidence

The sanitized host test constructs an unsorted map containing separate
8 MiB and 12 MiB ranges and a reserved hole. It verifies every one of
the 5,120 index/address round trips and tests clipping, excluded
descriptors, overlap and overflow refusal, and span-cap refusal.

The ordinary Q35/OVMF memory map provisioned the tested workload from
one span. To test actual discontiguous pages in ring 3, an additional
emulation-only profile selects at most 1 MiB at a time, intentionally
leaving 64 KiB gaps inside suitable conventional memory. It uses the
same Luau ELF, page-mapping path and physical return code. Both Q35
sector runs touched **four** separated spans, peaked at **960 physical
pages (3.75 MiB)**, returned every page on exit, and matched every
allocator measurement from the eager control. Startup backing remained
**448 KiB**. The synthetic host test demonstrates multi-descriptor
selection; the spread boots demonstrate real mapping and reuse across
physical gaps, not naturally fragmented firmware on physical hardware.

The pool remains dedicated to native Luau. This does not give storage,
other sandboxes, or DMA consumers access to it. It is still limited to
the single-vCPU Q35 identity-mapping model.

Reproduce with `make OUT=build-m56 MACHINE=pc-q35-7.2 check-native-backing-spans check-guest-native-demand`.
See [verification](../../evidence/m80-backing-spans/verification.txt).
