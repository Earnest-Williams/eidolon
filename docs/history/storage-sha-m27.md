# M27: verified SHA instructions on the removable seed's storage check

Eidolon reads exactly 4,096 bytes from its own boot volume, opens the file
read-only, and checks it against its packaged digest. It can use x86
SHA256RNDS2 for SHA-256 compression rounds. Message expansion and padding
remain portable. The seed checks CPUID for SHA and SSE2, then verifies that
firmware left XMM instructions usable. It tests the accelerated rounds
against the SHA-256 digest of `abc` and compares the result for the actual
file to the scalar digest before accepting the candidate. Absent, rejected
and verified paths are distinct in the boot log. FACTS in the post-firmware
shell reports the selected SHA path; CHECK reports the earlier read result.
CRC32C remains a separate, unchanged integrity check.

This is an adaptive integrity check, not a benchmark. Verification computes
both implementations, and this removable build does not persist a preferred
variant or stage an update. Persistent generation and watchdog rollback were
demonstrated separately in the older Q35 fixture (M23/M24).

```sh
make OUT=build-m27 check-storage-sha check-probe-host
make OUT=build-m27 check-native-shell
python3 tools/check_removable.py --native-shell --sha-ni --build-dir build-m27
```

Host verification ran the accelerated instructions on a SHA-capable processor
and compared every prefix length of the exact 4 KiB fixture against the scalar
path. Missing candidate, wrong known-vector result and wrong file result all
preserved the scalar digest. Host tests also exercised the native shell with
modeled I/O and separately verified the trial state machine. The restored QEMU 10.0.13 / OVMF 2025.02 test matrix checks
the same image with SHA-NI absent and present, matches the packaged SHA-256
with the host oracle, and drives the native PS/2 shell on Q35 using both SATA
and USB boot media. It checks the fail-closed keyboard gate on legacy i440fx
and corrupt/missing fixture cases. The archive's `qemu-removable/` files
are intended for emulation only. The storage seed remains read-only; its
separate Q35 recipe/XOR regression fixtures cover persistence and rollback.


See Intel's [SHA Extensions documentation](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sha-extensions.html)
for the instruction and state-lane conventions.
