# M59: Native package regression gate and disk handoff

M59 adds a repeatable release check without changing the guest runtime or
on-disk format. The disk handoff test boots the same test disk alternately
in the native and compatibility Luau profiles, four cold boots per NVMe
sector size. Native installs a strict package and its pinned consumer and
stores an LZ4 representation. Compatibility reads both and installs a
new active version. Native verifies the retained pin and rolls activation
back. Compatibility verifies the rollback and decodes the same object
after another cold boot. A host inspector also checks the final catalog,
retained manifests, object pool and selected object bytes.

From the repository root, with QEMU and OVMF configured:

```sh
make OUT=build-m59 MACHINE=pc-q35-7.2 check-native-package-gate
```

The gate runs the seven native package suites and the two independent
disk-handoff tests. Its default state directory is
`build-m59/native-package-gate`. Repeating the command reuses a passed
stage only when the EFI builds, firmware, emulator identity, host codec,
test source, profile and recorded log still match. Each stateful suite
runs as a unit. An interrupted or failed suite has no PASS receipt and
runs again from its own fresh disk. Use a fresh output or state directory
to force a completely new run. For an optional fault-profile gate, build
into a separate output directory with `GUEST_PKG_TEST=1`.

Catchable interruption signals stop the running test process group. A hard
kill cannot run cleanup, but any abandoned test writes to a separate
attempt log and cannot overwrite a future verified log. A receipt is
published atomically only after success. The acceptance test deliberately
interrupts the second handoff stage, resumes the full gate, verifies
all nine saved passes are reusable, then changes one saved log and
verifies that only its phase reruns:

```sh
python3 tests/native_package_gate_resume.py --machine pc-q35-7.2 --build-dir build-m59
```

See [direct handoff logs](../../evidence/m59-package-gate/handoff.txt) and
[interruption and regression logs](../../evidence/m59-package-gate/verification.txt).
This is package disk interoperability for the tested software builds on
Q35 with 512 B and 4 KiB NVMe sectors, not a claim about hardware or
arbitrary older disk formats.
