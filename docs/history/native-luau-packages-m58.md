# M58: Native Luau packages and checked activation

Eidolon’s native source guest now runs installed packages in the same ring-3
Luau interpreter as the shell, without the Linux personality. `require("name")`
resolves through the published catalog. Packages may import their own listed
modules with `require("./file.luau")`. EIDPKG2 imports retain their installed
manifest pins and never fall back to a different catalog version. The module
cache is per VM and keyed by controller-provided package view plus module name,
so two versions can coexist. Modules have their own globals. A failed load
clears its in-progress entry; a recursive import is rejected.

The resident controller still validates manifests, hashes and dependency
pins. It verifies source content before returning it to the worker. The native
profile uses the same object pool and raw, zero and LZ4 representations as the
compatibility profile; on-disk identity and format are unchanged. When a
compressed object needs a separate decoder, the native interpreter is stopped
while the isolated ring-3 decoder runs.

`install-checked` and `activate-checked` launch a fresh, noninteractive native
worker against the exact unpublished catalog. The worker must load the proposed
entry point successfully; an optional health expression must return the
boolean `true`. Health code has no filesystem API. A false result, error,
timeout or output failure rejects publication, including a timeout caught by
the package. The resident controller remains the only publisher. A check
that passes without publication is not a committed install.

Use the ordinary profile to run all package suites; use a separate output
directory for the fault-injection build:

```sh
make OUT=build-m58 MACHINE=pc-q35-7.2 check-guest-native-packages
make OUT=build-m58-cut GUEST_PKG_TEST=1 MACHINE=pc-q35-7.2 check-guest-native-packages
```

See [normal test results](../../evidence/m58-native-packages/verification.txt)
and [fault profile results](../../evidence/m58-native-packages/fault-profile.txt).
These cover Q35 with 512 B and 4 KiB NVMe sectors, not physical hardware.
The older compatibility build remains available. No JIT, automatic
recompression, or foreign package execution is enabled by this change.
