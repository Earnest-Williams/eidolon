# M65: Verify each Luau source payload once per transfer

Luau's package transport still sends at most 4 KiB per reply. The first
request for a source file resolves its exact package view and verifies
the full payload, including decoded size, SHA-256 and the source text
check. The resident controller keeps one bounded 64 KiB snapshot of
those already-verified bytes. Sequential requests for the same view,
module and next offset copy directly from that snapshot without reading,
decoding or hashing the payload again.

The snapshot is separate from the installer's scratch buffers and the
VM's cache of executed modules. It is not shared between workers. A
completed transfer, another storage request, a new input, an invalid
request, or a new worker invalidates the transfer. The existing object
reader and re-encoding lease semantics are unchanged. The controller
still verifies before returning the first byte; there is no disk-format
or wire-layout change.

## Evidence and reproduction

The serial controller command `pkg read-stats` shows successful verified
source transfers and continuation slices since boot. Counters report
operations, not latency or NVMe command counts.

The test imports a 64 KiB helper whose return statement is at the very
end. Its 16 replies cost one verification plus 15 continuations, versus
16 full payload verifications in the previous implementation. A small
entry module accounts for one additional verification in the measured
totals. Repeating `require` in the same worker adds no payload verification.
Both profiles check an unpublished install, and a fresh VM then imports
the same disk under the other profile, with no changes to the disk.
Both 512 B and 4 KiB logical sector sizes are covered.

```sh
MACHINE=pc-q35-7.2
make OUT=build MACHINE="$MACHINE" check-native-package-gate
python3 tools/check_guest_package_reads.py --machine "$MACHINE" --build-dir build
```

See [read counts](../../evidence/m65-package-reads/counts.txt) and
[package gate](../../evidence/m65-package-reads/gate.txt), plus the
[compatibility module suite](../../evidence/m65-package-reads/compat-modules.txt). This is not a
filesystem-wide decoded-page cache. No physical-device performance or
16-fold end-to-end speed-up is claimed.
