# Build, test, and read the evidence

For current receipt and scope rules, see [M103 storage lineage](history/eidolonfs-lineage-m103.md).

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
and the three [bundled GCC 14 runtime archives](history/native-cxx-bundle-m96.md).
The build checks the archive bytes before using them and does not look for
matching runtime archives on the host. You still need a compatible host
compiler, headers and linker; this is not a bundled compiler or sysroot.
Same-host repeat builds and cross-host reproduction are separate checks.

## Compare a native build with an independent host

The GitHub CI **Native build hashes** job builds from a fresh archive of
the exact tested commit in its Debian container. Download its
`native-build-hashes` artifact and extract `native-build.json`. The receipt
records the Git commit, a build-input digest, observed toolchain provenance,
and SHA-256 for `build/guest/native-source.elf` and
`build/guest-native-source/BOOTX64.EFI`. The job also prints both digests.

On a separately set-up host, with the native build tools on PATH, use the
commit in the receipt, not an arbitrary local checkout or the PR head.
On a PR run GitHub normally builds a synthetic merge commit; fetch
`refs/pull/<PR number>/merge` promptly if that commit is not already local,
and verify it is the one in the receipt. On a `main` push, fetch `main`.
The script archives the selected Git commit, so working-tree edits and stale
build outputs cannot become part of the comparison.

```sh
# Run from the repository root. Set CI_COMMIT to git_commit from the receipt.
python3 tools/check_native_build_repro.py --revision "$CI_COMMIT" --work-dir /tmp \
  --compare /path/to/ci/native-build.json --receipt /tmp/native-local.json \
  --log /tmp/native-local.log
```

A green GitHub job proves the receipt was published, not that the second
build matched. The comparison requires the same commit and input digest
and independently matches both artifact hashes. A failure names which
output differs and gives both hashes; retain both receipts and logs.
A matching run proves this revision on those two hosts, not arbitrary
compilers, Fedora-native builds, or the compatibility Luau ELF. See the
[first completed cross-host comparison](../evidence/native-build-cross-host.md).

## Test the layer you changed

Run these separately or select the exact relevant target:

```sh
make MACHINE=pc-q35-7.2 check
make MACHINE=pc-q35-7.2 check-frame-pool-host check-guest-frame-pool
make MACHINE=pc-q35-7.2 check-guest-native-source check-guest-native-packages
make check-editor-model  # pure Luau document/commands/storage adapter
make check-workbench LUB_REPO=../lub  # includes the native editor and cold bytes
make MACHINE=pc-q35-7.2 check-efs check-guest-nvme-reset
make MACHINE=pc-q35-7.2 check-guest-broker-multi check-guest-broker-flush
make MACHINE=pc-q35-7.2 check-guest-native-journal check-guest-native-broker-fs
make MACHINE=pc-q35-7.2 check-guest-native-broker-parity check-guest-native-promotion
make MACHINE=pc-q35-7.2 check-guest-native-write-protection
make MACHINE=pc-q35-7.2 check-release-native-host-defaults
make MACHINE=pc-q35-7.2 check-guest-native-time  # M98/M99 time, M100 receipts, host log/console/keyboard
make MACHINE=pc-q35-7.2 check-guest-local-console  # M100-M102 log, console, keys, IRQs, settings, NVMe MSI-X, crash dumps
```

`make check` checks the base seed rather than the complete project. The
native broker-fs runner uses normal and dedicated fault images, both sector
sizes, real guest serial input, fresh QEMU boots, exported filesystem
bytes, and generation counts. Its companion journal test checks the
append-only API, not the ordinary draft path. Broader hardware port and host
experiments are documented with their own commands.

Checks that guard against malformed firmware, devices and on-disk data, and
the review findings left unchanged, are listed in
[defensive bounds](defensive-bounds.md).

## No compatibility commitments yet

Eidolon has no released or milestone builds that anything depends on. The
M-numbers are development checkpoints. Until Earnest explicitly declares a
stable point, **no version constrains a later version**. That applies to:

- EidolonFS on-disk layouts and feature bits;
- receipt, log, settings and crash-area formats;
- broker and IPC wire and status codes;
- console commands and their replies;
- Luau libraries and C interfaces.

A later version may change or remove any of them without compatibility
code, migration, version negotiation or feature gating.

Where code today reads an older format, or a feature bit makes older
builds refuse a volume, that is current behaviour and a convenience for
development volumes. It is not a promise, and it can be dropped. Docs that
say "older builds refuse …" or "version 1 is still read" describe
behaviour, not commitments.

"Release gate", "release register" and "release ZIP" name the verification
process for an exact source archive. They do not mean a release has been
published.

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
on pushes to `main`, except changes that touch only Markdown files (it can
still be started by hand with `workflow_dispatch`). A change to
`docs/release-register.json` is not Markdown-only and still runs. It archives the commit under test with `git archive`
(the gate refuses dotfiles, so dotfiles and dot directories such as `.github/` are excluded) and runs
each register check as its own job through `tools/release_gate.py --only
CHECK --scope mapped`. A separate job runs `make check` and the gate's unit
tests. Jobs use a `debian:trixie` container with QEMU TCG, Debian's 4 MiB
OVMF and GCC 14. Each job uploads its JSON report and logs.

For the opt-in SMP image, `native-smp-bringup` checks 1, 2 and 4 vCPUs
with both 512-byte and 4 KiB NVMe sectors, working copy and launch coexistence,
and an injected AP stall. `native-smt` checks Q35 physical-core grouping.
`ap-probe` exercises isolated AP boot and shootdown at 1, 2, 4 and 16 vCPUs;
`core-pools` checks timer normalization and pool policy on the host.
These jobs come from the same register as the default native runtime.

A sharded run reports `PARTIAL` per job, never `PASS`, and claims whose
checks ran elsewhere are `not-run`. CI is a regression signal for pull
requests, not a release verdict: a release still needs one full
`check-release` run against the exact ZIP whose hash it reports. CI's
archive is not byte-identical to a hand-made release ZIP.

- [Invariant register](release-register.json)
- [Gate design and result rules](history/release-gate-m84.md)
- [M91 targeted evidence](../evidence/m91-native-broker-fs/verification.txt)

In a failure report include the exact image, machine, sector size, last
good serial marker, and whether publication was known or uncertain. Inspect
the cold image independently; never rerun a mutation just because its
acknowledgment was lost.
