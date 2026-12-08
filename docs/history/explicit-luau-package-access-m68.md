# M68: Luau packages don't inherit the shell's filesystem access

A module loaded by `require` now starts with an allowlist of ordinary Luau
language facilities, its own module globals, a package-local `require`,
and console output. It does not inherit the shell's `fs` global.
Module-local imports and exact dependency resolution are unchanged.
Native and compatibility use the same package-environment policy.

The shell still has its scoped `fs` object. To let a package work on data,
prefer passing the data, or explicitly pass only the operation it needs.
For example, an exported function can accept a read callback:

```luau
local tool = require("tool")
tool.run(function() return fs.read("input.txt") end)
```

The package can retain a callback it is given, so choose what to delegate
accordingly. This is not a separate VM or independent quota for each
package. Health checks still run without a shell filesystem capability,
and publication still belongs to the resident controller.

The changed execution contract is labelled `native-v2` and `compat-v2`.
Commands explicitly targeting an older profile are refused before starting
a trial. Existing unchecked and unqualified checked commands are unchanged.
An installed module that previously used global `fs` needs to be adapted;
its package and disk formats are unchanged.

## Verification

The module suite verifies the absence of global `fs` in package entries
and helpers, then reads a known file through the explicitly passed
`fs.read` callback. It repeats these checks through package replacement
and cold activation rollback. The full package gate also covers profile
selection, exact dependencies, object decoding and disk handoff on both
512 B and 4 KiB QEMU NVMe sector sizes.

- [Native package gate](../../evidence/m68-package-authority/gate.txt)
- [Compatibility module suite](../../evidence/m68-package-authority/compat-modules.txt)
- [Compatibility health suite](../../evidence/m68-package-authority/compat-health.txt)

No physical hardware testing was performed.
