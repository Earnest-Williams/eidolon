# M64: Empty Luau package helpers

The manifest generator and installer allow zero-length non-entry
files, but the shared Luau loader used to reject an empty helper even
after the controller verified it. The loader now accepts a verified
zero-length reply for a named helper and compiles empty source without
allocating a source buffer. No return value becomes `true`, as for
other modules. This result is cached normally. Entry files still
must contain nonempty source, and the controller still verifies the
manifest and content digest. There is no disk or ABI change.

The module fixture imports empty, whitespace-only, comment-only, and
explicit-nil helpers twice. It exercises them during checked install,
ordinary imports, checked reactivation and cold restart, on both
runtime profiles and both tested logical NVMe sector sizes.

```sh
make OUT=build MACHINE=pc-q35-7.2 check-native-package-gate
python3 tools/check_guest_package_modules.py --machine pc-q35-7.2 --build-dir build --native
python3 tools/check_guest_package_modules.py --machine pc-q35-7.2 --build-dir build
```

See [native](../../evidence/m64-luau/native-modules.txt),
[compatibility](../../evidence/m64-luau/compat-modules.txt), and
[package gate](../../evidence/m64-luau/qemu-package-gate-final.txt).
This closes the M60 review's empty-helper inconsistency, not the
separate repeated-verification overhead for larger modules or the
native Luau-to-broker integration. No physical hardware was tested.
