# M60: Shared Luau package loader

Native and compatibility Luau guests now use the same implementation of
`require`. Each guest supplies its own transport and worker-local nesting
counter. The common loader validates names, requests verified package views
and source from the resident controller, and applies the same cache,
module-local globals, cycle detection and nesting limit in both guests.
Nothing changes in the package format, the storage protocol, or who is
allowed to publish. The Linux-hosted shell is unchanged.

The cache key is the verified package view plus the module name, not source
content. That distinction lets byte-identical source run under two distinct
manifest contexts and observe the dependencies pinned by each. The exact
dependency suite checks both import orders. The module suite additionally
retries a failed nested import twice in the same VM: it reports the actual
missing module on both attempts, and an unrelated package still loads.
Source and bytecode buffers and the in-progress marker are released on
failure, under the same protected Luau call in both profiles.

Build and test from the repository root with QEMU and OVMF configured:

```sh
make OUT=build-m60 MACHINE=pc-q35-7.2 check-native-package-gate
make OUT=build-m60 MACHINE=pc-q35-7.2 check-guest-package-modules check-guest-package-deps
```

The [gate results](../../evidence/m60-shared-loader/gate.txt) and
[profile results](../../evidence/m60-shared-loader/profiles.txt) cover 512 B
and 4 KiB NVMe sectors in Q35. They cover the two guest profiles, not
physical hardware or unsupported package transports.
