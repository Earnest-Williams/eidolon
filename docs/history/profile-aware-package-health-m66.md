# M66: Package health checks name the runtime they use

Native and compatibility Luau share a package catalog and loader, but
they are not the same execution environment. For example, the native
worker has a 4 MiB Luau arena and a separate compiler arena, while the
compatibility VM accounts against a 32 MiB limit. Those are different
allocation models, not directly comparable total process quotas.

`pkg runtime` identifies the active execution profile at the resident
controller. The two supported package profiles are `native-v1` and
`compat-v1`. Health start, pass and fail records now name the profile
that actually ran the check. The narrow native ABI fixture has a
different label and still does not support package health.

For deployment commands that must test a specific runtime:

```text
pkg runtime
install-checked-for native-v1 mathlib 1 require("mathlib").double(21)==42
activate-checked-for compat-v1 mathlib 1 require("mathlib").double(21)==42
```

The controller rejects a wrong profile before opening a draft or
starting the health worker. With the right profile it runs the usual
fresh, read-only trial against the exact proposed catalog. Existing
`install-checked` and `activate-checked` commands remain supported and
report which profile they checked.

A result proves the chosen predicate passed in that execution profile,
with that proposed catalog and the health worker's limited authority.
It is not an operational readiness guarantee for filesystem-dependent
scripts. A prior pass in one profile does not replace a fresh check in
the other. Profile labels are not artifact hashes, no health attestation
is persisted on disk, and cold boot does not automatically certify or
revalidate installed packages. The package and filesystem formats are
unchanged.

## Verification

On Q35 the handoff test boots one disk four times, switching between
native and compatibility. On both NVMe sector sizes it rejects the
wrong profile before a trial or any writes, accepts correctly targeted
checks, and verifies that exact dependencies and a compressed object
survive activation rollback. The health suite separately asserts
profile-labelled success and failure, including error/deadline paths
that leave the disk unchanged.

```sh
MACHINE=pc-q35-7.2
make OUT=build MACHINE="$MACHINE" check-native-package-gate check-guest-package-health
```

See [handoff](../../evidence/m66-health/handoff.txt),
[compatibility health](../../evidence/m66-health/compat-health.txt), and
[the nine-stage package gate](../../evidence/m66-health/gate.txt).
