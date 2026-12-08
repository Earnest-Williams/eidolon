# M53: Inspect installed Luau packages

Use these commands at the Eidolon serial controller:

| Command | Shows |
| --- | --- |
| `pkg list` | All installed versions, including inactive versions you can switch back to, with their format, entry point and manifest digest. |
| `pkg show NAME VERSION` | One installed version and the exact versions and digests it directly pins. |
| `pkg why NAME VERSION` | Every installed version that directly pins the target, including retained inactive consumers. The target's own active or retained state is shown first. |

Example:

```text
eidolon> pkg why lib 1
EIDOLON_PKG_INSPECT committed generation=0007
  lib 1 retained EIDPKG2 entry=main.luau sha256=…
  pinned by alpha 1 retained sha256=…
  pinned by beta 1 active sha256=…
EIDOLON_PKG_INSPECT_OK
eidolon> remove lib 1
EIDOLON_PKG_REFUSED dependency-pinned by alpha 1 retained
```

A refused removal names one blocker. Use `pkg why` to see the full
list before deciding what you want to keep. An active version cannot be
removed even if it has no dependents. Inactive versions still count as
dependents until explicitly retired. Staged versions and retired
tombstones do not appear in the listing. Nothing is removed automatically.

The inspection commands are read-only, operate on the committed view
even if a worker has a sealed draft, and do not evaluate package code.
They parse manifests and verify active digests against the catalog.
For retained versions they report the SHA-256 of the installed
canonical manifest. They report declared pins, not a recursive
dependency graph or a fresh check of every payload byte. If the
metadata is missing or inconsistent, an inspection is marked refused,
not successful. Successful reads end with `EIDOLON_PKG_INSPECT_OK`.

There are no changes to the Luau API, manifest formats, or object pool.

## Verification

```sh
make -j8 OUT=build-m53 check-guest-package-inspect check-guest-package-deps \
  check-guest-package-modules check-guest-package-objects \
  check-guest-package-health check-guest-packages
```

On both emulated NVMe sector sizes the test checks empty inventory,
active and retained versions, legacy manifest format, exact digests,
two retirement blockers and their release, cold boot, a sealed draft
that inspection leaves untouched, and refusal of mismatched catalog
metadata. See [test evidence](../../evidence/m53-package-inspection/verification.txt).
