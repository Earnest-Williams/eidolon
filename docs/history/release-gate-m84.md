# M84: Verify the archive we intend to ship

Run `make check-release RELEASE_ZIP=/path/to/trusted-source.zip RELEASE_REPORT=/path/to/new-report.json MACHINE=pc-q35-7.2`.

The gate hashes the ZIP bytes it unpacks, uses a fresh output directory
inside that unpacked tree, and uses the Luau source shipped in the ZIP.
It does not reuse the working tree, prior build products or receipts.
It checks that the embedded register equals the one used to run the gate.
Use only trusted release archives: running them builds and executes their
tests. This is not a sandbox for third-party source.

[The register](../release-register.json) maps claims to existing host and
Q35 suites and explicitly names each required profile. Each profile
must have exactly one expected terminal PASS and the suite must exit
zero. Missing, skipped, duplicated or failing results do not pass.
The report records SHA-256, toolchain, machine, status per profile and status per
claim. Suite output is saved in a separate report log directory.

Default scope is **full**. A mapped-only run can use
`RELEASE_SCOPE=mapped` to gather evidence while coverage is incomplete.
That run still reports **INCOMPLETE** if gaps remain. An actual failing
check exits nonzero in either scope; the full scope also exits nonzero
for any register gap. The archived register lists those gaps and does
not convert historical verification into fresh evidence.

Validate the gate itself with `make check-release-gate-host`.
It covers a nominal success, a required profile missing even with zero
exit, a failing required suite, skips and duplicate terminal results,
and the source-archive extraction boundary.

This is an item 5 verification slice. It does not move NVMe, broker
memory or Luau storage routing. The native same-host rebuild uses an independent output tree and
requires byte-identical ELF and EFI images. It does not vendor the C++
runtime, reproduce on a second host or choose a license. The exact-archive
report is separate from the ZIP to avoid hashing a file that contains
its own hash.
