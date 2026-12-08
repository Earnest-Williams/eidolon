# M51: Package-local Luau modules

A package entry or helper can use `require("./helper.luau")` to load
another Luau file from the same installed package version. List each
helper in the normal package manifest with its length and SHA-256.
There is no new on-disk format. For example:

```lua
-- main.luau
local arithmetic = require("./arithmetic.luau")
return {answer = arithmetic.twice(21)}
```

```lua
-- arithmetic.luau
return {twice = function(n) return n * 2 end}
```

```sh
python3 tools/eid_pkg_manifest.py example 1 main.luau main.luau arithmetic.luau
```

Save the manifest and its listed files in `/work/inbox/example/1`,
then run `install-checked example 1 require("example").answer==42`
at the trusted controller. At the Luau prompt, use
`print(require("example").answer)`. Helpers can import sibling
helpers. Each source runs in its own module environment, so globals
assigned by one module are not visible to its siblings or the shell.
Packages that used to write globals into the normal shell should
return those values instead. Successful
loads are cached by package and module in the current session.

The controller resolves both entry and helper through the same
published manifest, or the same proposed manifest inside a read-only
checked-install session. It verifies the manifest binding and source
length/hash before returning bytes; lookup never falls back to a work
directory or the host. Compilation, module environments, and
cycle detection remain in ring 3. Local imports accept a flat
`./file.luau` basename, not directory paths or parent traversal.
Only a package module's bound `require` can use that spelling;
the shell's `require` takes a package name. The main file has
one identity and cannot be imported as a helper; use the package name.
Cross-package imports still use the single active catalog. This
milestone does not add per-consumer dependency pins or expose assets.

## Verification

```sh
make -j8 OUT=build-m51 check-guest-package-modules check-guest-package-health \
  check-guest-package-recode check-guest-packages check-guest-luau
```

Both Q35 NVMe sector widths exercise cache identity, nested helpers larger than 4 KiB,
per-module globals, per-package name separation, checked upgrades,
cold boots, rollback, and rejection of cycles, parent paths, entry
aliases, unlisted files, and mis-hashed staged helpers. The disk
inspector also verifies that failed installs do not publish a version.
See [verification](../../evidence/m51-package-modules/verification.txt).
