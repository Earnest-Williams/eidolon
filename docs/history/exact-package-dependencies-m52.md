# M52: Exact versions for Luau package dependencies

New packages can declare dependencies by name, exact version and the
SHA-256 of the dependency's complete canonical manifest. Two packages
can now load different versions of the same library in one Luau
session. Changing the active catalog entry changes what the shell
gets directly; it does not change either package's dependency.

## Create the manifests

For a library that needs no dependencies:

```sh
python3 tools/eid_pkg_manifest.py --strict mathlib 1 main.luau path/to/main.luau > mathlib.manifest
```

After staging and installing that library, build an application manifest
using its exact manifest digest:

```sh
digest=$(sha256sum mathlib.manifest | cut -d ' ' -f 1)
python3 tools/eid_pkg_manifest.py --dep mathlib 1 "$digest" app 1 main.luau path/to/app/main.luau > app.manifest
```

Stage each generated file as `manifest` in that version's inbox
directory, with its source. In the application, use
`require("mathlib")` as before. Install dependencies before consumers
and use `install-checked` to verify behavior before publishing.

The versioned manifest tag is `EIDPKG2`. It has up to eight unique
`dep NAME VERSION SHA256` lines, sorted by name after the entry line
and before the file records. Libraries pinned this way must themselves
use EIDPKG2, even if they have no dependencies. That keeps the rule
transitive. The shell still chooses its root package from the published
catalog. An EIDPKG2 module cannot silently fall back to that catalog
for an undeclared dependency. EIDPKG1 packages still load with their
legacy catalog behavior. No file data layout, codec, or content ID
format changed; the old shell protocol refuses to load EIDPKG2 modules.

The controller validates declared direct pins at install and activation
and verifies the manifest identity again on resolution and read.
Modules continue to compile and run in ring 3. The ring-3 cache
distinguishes the exact installed versions, including their local
helpers. This profile permits 32 resolved versions per Luau session.
Checked installation uses the proposed catalog, not an early public
switch. Attempts to retire an inactive version are refused if any
installed manifest, including an inactive application version, names
it. Retirement still does not collect payload objects.

This is an exact lock, not a semver solver, network package registry,
or general garbage collector. Existing EIDPKG1 dependencies must be
published as a new EIDPKG2 version before new strict consumers can pin them.

## Verification

```sh
make -j8 OUT=build-m52 check-guest-package-deps check-guest-package-modules \
  check-guest-package-health check-guest-packages check-guest-package-recode \
  check-guest-package-objects check-guest-luau
```

The Q35 suite loads two versions of `calc` in either order in a single
VM, with each loading its own version of `base` from a package-local
helper. It checks cold boot, active-catalog switches, rejection of
wrong digests, absent versions, undeclared dependencies and legacy
targets, and refusal to remove a dependency until its retained
consumer is removed. Both emulated NVMe sector sizes are covered.
See [verification](../../evidence/m52-package-deps/verification.txt).
