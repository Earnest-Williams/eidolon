# Build, test, and read the evidence

[Project status](../PROJECT-STATUS.md) · [Roadmap](current-roadmap.md)

## Start from the source archive

This is a source ZIP. Extract it to a fresh working directory, enter
`eidolon-os`, and keep the original ZIP for its hash. Build/test on a
disposable QEMU volume, not a system disk. Have Make, Python 3, Clang/LLD
(including the x64 Windows target and `lld-link`), host C/C++ tools and
binutils, QEMU x86-64 with TCG/Q35 and a matching OVMF code/variables pair.
Set `OVMF_CODE` and `OVMF_VARS` if firmware discovery fails. A runner uses
its own writable copy of the variable template; do not edit the template.

The native Luau guest links [bundled Luau and musl](../vendor/SHA256SUMS)
and the three [bundled GCC 14 runtime archives](native-cxx-bundle-m96.md).
The build checks the archive bytes before using them and does not look for
matching runtime archives on the host. You still need a compatible host
compiler, headers and linker; this is not a bundled compiler or sysroot.
Same-host repeat builds and cross-host reproduction are separate checks.

## Test the layer you changed

Run these separately or select the exact relevant target:

```sh
make MACHINE=pc-q35-7.2 check
make MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool
make MACHINE=pc-q35-7.2 check-guest-native-source check-guest-native-packages
make MACHINE=pc-q35-7.2 check-efs check-guest-nvme-reset
make MACHINE=pc-q35-7.2 check-guest-broker-multi check-guest-broker-flush
make MACHINE=pc-q35-7.2 check-guest-native-journal check-guest-native-broker-fs
make MACHINE=pc-q35-7.2 check-guest-native-broker-parity check-guest-native-promotion
make MACHINE=pc-q35-7.2 check-guest-native-write-protection
make MACHINE=pc-q35-7.2 check-release-native-host-defaults
```

`make check` checks the base seed rather than the complete project. The
native broker-fs runner uses normal and dedicated fault images, both sector
sizes, real guest serial input, fresh QEMU boots, exported filesystem
bytes, and generation counts. Its companion journal test checks the
append-only API, not the ordinary draft path. Broader hardware port and host
experiments are documented with their own commands.

## Verify a release rather than an old build directory

```sh
make MACHINE=pc-q35-7.2 check-release \
  RELEASE_ZIP=/absolute/path/eidolon-os-m97-native-host-defaults.zip \
  RELEASE_REPORT=/absolute/path/new-m97-report.json \
  RELEASE_JOBS=4
```

Use a new report filename, as the runner creates a matching log directory.
The gate extracts and validates the ZIP, compares the included register to
the one invoking it, builds from the extracted source, and checks explicit
unique PASS records for each profile. A zero exit or an anecdotal boot is not
enough. The JSON records exact archive/register hashes, toolchain, scope,
suite/profile results and mapped claims, with logs separate. Compare its
`sha256` to your ZIP; a docs-only edit changes the hash. No uncovered
**registered** claims is not the same as every roadmap item being done.

## Continuous integration

[GitHub Actions](../.github/workflows/ci.yml) runs on every pull request and
on pushes to `main`. It archives the commit under test with `git archive`
(the gate refuses dotfiles, so dotfiles and dot directories such as `.github/` are excluded) and runs
each register check as its own job through `tools/release_gate.py --only
CHECK --scope mapped`. A separate job runs `make check` and the gate's unit
tests. Jobs use a `debian:trixie` container with QEMU TCG, Debian's 4 MiB
OVMF and GCC 14. Each job uploads its JSON report and logs.

A sharded run reports `PARTIAL` per job, never `PASS`, and claims whose
checks ran elsewhere are `not-run`. CI is a regression signal for pull
requests, not a release verdict: a release still needs one full
`check-release` run against the exact ZIP whose hash it reports. CI's
archive is not byte-identical to a hand-made release ZIP.

- [Invariant register](release-register.json)
- [Gate design and result rules](release-gate-m84.md)
- [M91 targeted evidence](../evidence/m91-native-broker-fs/verification.txt)

In a failure report include the exact image, machine, sector size, last
good serial marker, and whether publication was known or uncertain. Inspect
the cold image independently; never rerun a mutation just because its
acknowledgment was lost.
