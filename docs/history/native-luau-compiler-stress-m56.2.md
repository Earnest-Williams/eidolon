# M56.2: Native Luau compiler stress campaign

M56.2 expands the M56.1 source conformance harness, not the runtime.
Three deterministic seeds generate 4,096 serial programs and 75 stored
programs each. Every program runs against the pinned Luau 0.748 host oracle
and against the native ring-3 build in Q35 with 512-byte and 4 KiB NVMe sectors.

The generator combines arithmetic and conditional expressions with closures,
varargs, interpolation, table mutation, and loops. Python computes the expected
values independently. The stored cases add generic type syntax, multiline
programs with errors well after the first line, source lengths up to 65,536
bytes, and accepted and rejected cases around parser recursion, locals, and
call-register limits. Stored cases are interleaved with serial submissions in
the same worker. Rejected inputs must leave that prompt usable, and an already
sealed draft in the failing session must not be published.

Build the normal guest and oracle, then repeat the campaign:

```sh
make OUT=build-m56 guest-native-source build-m56/host/luau-compiler-oracle
for seed in 0x56c0de 0x5eed23 0xe1d056; do
  python3 tools/check_native_compiler_stress.py --machine pc-q35-7.2 \
    --build-dir build-m56 --cases 4096 --seed "$seed" || exit
done
```

All 25,026 guest executions matched host results or diagnostics. Both sector sizes
recovered after rejections and refused publication of the sealed draft.
No compiler or runtime changes were needed.

See [test evidence](../../evidence/m56-compiler-stress/verification.txt) for
corpus fingerprints, classifications and run results. This compares returned
values and diagnostics, not bytecode identity or coverage of every optimizer
path. It does not test JIT, raw bytecode input, or physical machines.
