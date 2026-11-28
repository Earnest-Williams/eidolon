# Task 2 checkpoint: native Luau image and stack backing

Parent checkpoint: `eidolon-task2-native-image-backing.zip`,
SHA-256 `f9847fdc3560b1abc7162baf6229f6c78e46dbdfe3e3989b1c38e389cc2cc8c4`.
The earlier 143-profile report applies to the allocator candidate, not this
archive. This archive contains focused evidence, not a full release verdict.

## What changed

The native Luau launch now admits the validated executable pages and all
256 pages of the 1 MiB user stack in one allocator operation. Stack pages
need not be physically contiguous. The guest keeps the same virtual stack
bounds and permissions; the resident span check now reads the actual stack
entries in the page table. The static stack remains only in the non-demand
control and legacy paths. The mailbox is unchanged.

After return to the resident page-table root, teardown clears the worker's
image and stack mappings, retires the backing, scrubs it, and closes the
existing rotating owner. The demand pool reserves up to 1,024 image pages
plus 256 stack pages. Recovery, NVMe and broker allowances are unchanged.

## Verified and still open

The Q35 512-byte and 4096-byte NVMe runs checked that every one of 297
image pages and 256 stack pages returned after five warm launches and one
cold launch per sector size. These scenarios cover normal publication,
compiler errors, deadline and out-of-memory. The native REPL, broker/direct
promotion, native loader, allocator host checks and fragmented backing
comparison also passed. Results are in
`evidence/task2-native-stack/focused-verification.txt`.

The mailbox, private page tables and child account still need to move.
Codec and broker fixed state is unchanged. The 12 checked Luau lifetimes
are not the planned 100-plus integrated test; the allocator fixture's 100
cycles do not substitute for that test. No hardware, licensing or
toolchain changes were made.

```sh
make -j12 MACHINE=pc-q35-7.2 check-guest-native-source check-guest-native-promotion \
  check-guest-native-bootstrap check-native-backing-spans check-frame-pool-host
```
