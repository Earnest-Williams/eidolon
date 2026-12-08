# M56.1: Native Luau compiler differential fuzz pass

The corpus generates bounded, ordinary Luau programs with typed locals,
arithmetic, literal radices and separators, closures, loop control,
tables and formatting. It also generates ordinary syntax errors,
compiler-semantic errors and runtime errors. Two larger committed
scripts exercise the separate `:run` route near its 64 KiB limit.

The reference is the same pinned Luau compiler and VM on the host,
and most valid cases have an independently calculated result.
For each case the harness compares its classification and exact
result or diagnostic. After rejection it sends a known-good input,
then verifies that a previously sealed draft cannot be published
and that the selected generation is unchanged. The suite tests
source handling and observable behavior, not arbitrary bytecode,
a vulnerability exploit, or proof that every program is correct.

## Fixed: binary-prefix conversion parity

The first run found three distinct output mismatches on both QEMU
sector sizes: valid base-2 inputs such as `tonumber("0b101", 2)`
returned nil in the native guest but 5 on the host. Both compiled the
source successfully. The issue was in the native C23 symbol bridge:
it had delegated all conversions to musl's non-C23 entry points.

The bridge now recognizes a binary prefix only for base 0 or 2
and only when a binary digit follows. Non-binary paths still use
musl. The binary branch handles sign, end pointer, overflow, and
errno for all three signed and unsigned entry points. It does not
change Luau's source literal syntax or the compiler itself.

## Repeat the verification

```sh
make -j8 OUT=build-m56 check-native-compiler-fuzz check-native-luau-integer \
  check-guest-native-source check-guest-native-luau
python3 tools/check_native_compiler_fuzz.py --machine pc-q35-7.2 \
  --build-dir build-m56 --seed 0x560fff --cases 2400
```

The numeric host test compares 17,496 text/base inputs across
`strtol`, `strtoul` and `strtoull`, including boundary and overflow
cases, with AddressSanitizer and UndefinedBehaviorSanitizer.
The QEMU campaign logs its seeds, corpus digests, sector geometries
and exact counts. See the [test evidence](../../evidence/m56-compiler-fuzz/verification.txt).
