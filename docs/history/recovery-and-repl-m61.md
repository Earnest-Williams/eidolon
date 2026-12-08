# M61: durable remounts and Luau binding consistency

M61 is the first repair milestone following the M60 review. It keeps the
EidolonFS format and controller publication authority unchanged.

## What changed

1. EidolonFS validates the root pair and fences the device cache before
   publishing any mounted view. If the fence fails, it reports I/O and the
   volume stays unavailable, including to policy-read-only callers. A
   device without a flush callback must provide already durable reads.
   A separate case, unreadable pin metadata after a successful fence, still
   downgrades the mount to degraded read-only.
2. The NVMe path quarantines the controller after a command's completion
   becomes uncertain. It stops issuing commands and avoids reusing the DMA
   page in software. A known completion with a command error is not the same
   as an uncertain completion. This is containment, not a controller
   reset or recovery implementation.
3. The broker returns storage unavailable rather than reading receipts from
   an unavailable mount. Its existing restart/replay protocol is unchanged.
4. Hosted and compatibility Luau now keep mutable globals out of the
   compiler/VM import cache and hide `_G`, matching the native profile.
   Closures see later assignments, including shadowed libraries.
5. The native ELF normalizer now includes a build-time instruction audit
   alongside its link and symbol checks.

## Evidence

| Layer | Result | Evidence |
| --- | --- | --- |
| Host filesystem and worker | Warm recovery fence, repeated failed mounts, cold durability, 21 next-commit cuts; existing 27 power-fault cases, 500 reclaimed generations, 18,000 malformed metadata cases | [host](../../evidence/m61-recovery/host.txt) |
| Host pins and recycling | 24 pin crash cases and 42 retirement/publication cuts, plus retained readers and physical reuse | [pins](../../evidence/m61-recovery/pins.txt) |
| Q35, 512 B and 4 KiB logical NVMe sectors | Existing broker, scoped-file, and multi-client restart/replay checks | [broker](../../evidence/m61-recovery/qemu-broker.txt), [files](../../evidence/m61-recovery/qemu-broker_files.txt), [multi-client](../../evidence/m61-recovery/qemu-broker_multi.txt) |
| Q35, both sectors | Native compiler and REPL via NVMe, including cold rerun | [native source](../../evidence/m61-recovery/qemu-native_source.txt) |
| Hosted and Q35 compatibility, both sectors | Cross-input closure and library rebinding, hidden `_G`, no disk changes | [bindings](../../evidence/m61-recovery/bindings.txt) |
| Q35 package gate | All nine stages passed, including four cold boots per sector size alternating between native and compatibility profiles | [package gate](../../evidence/m61-recovery/qemu-package.txt) |

## Re-run

Use the build prerequisites in the main README. Set `MACHINE` to the Q35
machine type available in your QEMU (the recorded run used `pc-q35-7.2`).
The binding test uses the already built compatibility package/recode image.

```sh
MACHINE=pc-q35-7.2
OUT=build
make OUT="$OUT" MACHINE="$MACHINE" check-efs-host check-efs-worker check-eid
make OUT="$OUT" "$OUT/host/check_pins"
ASAN_OPTIONS=detect_leaks=0 "$OUT/host/check_pins"
make OUT="$OUT" MACHINE="$MACHINE" check-native-package-gate
make OUT="$OUT" guest-broker guest-broker-files guest-broker-multi
for case in broker broker_files broker_multi native_source; do
  python3 "tools/check_guest_${case}.py" --machine "$MACHINE" --build-dir "$OUT" || break
done
PYTHONPATH=tools python3 tests/check_luau_bindings.py --machine "$MACHINE" --build-dir "$OUT"
```

## Still open from the review

QEMU verified the normal NVMe path and existing broker restart scenarios,
not a controller timeout with outstanding DMA or failed flush plus cold
receipt lookup in the guest. Controller reset/recovery, broker containment
and cumulative budgets, and the native Luau-to-broker integration are
still open. No cross-host reproducibility, physical hardware, or
performance claims are made here.
