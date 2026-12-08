# M54.2: Faster native startup and page initialization

The ELF loader no longer wipes its entire 4 MiB backing buffer on each
start. It first validates the same segment plan, then initializes every
byte it will map: file bytes are copied, and BSS plus leading/trailing
page slack are zeroed. Unused backing pages remain unmapped. The page
tables and stack still reset. For the current fixture, ELF zero-fill
fell from 4,194,304 bytes to 7,377 bytes; both builds copy 4,911 file
bytes and map 12,288 image bytes. These counts exclude the separate
stack and page tables.

Startup and mapping use bounded x86-64 string operations in place of
byte-at-a-time loops. Anonymous mappings check the complete requested
range before modifying it and zero each contiguous physical backing
span before publishing PTEs. A virtual range crossing the two backing
arrays clears them separately. No change to memory permissions, the
2 MiB per-call and 40 MiB per-input mapping limits, publication
authority, or Linux compatibility mode.

## Paired comparison

```sh
make -j8 OUT=build-m54-speed check-guest-native-abi check-guest-native-bootstrap \
  check-guest-luau check-guest-package-deps check-guest-package-inspect \
  check-guest-worker check-efs-host
make -j8 OUT=build-m54-speed-ref GUEST_RT_REFERENCE=1 guest-native-abi
python3 tools/bench_native_abi.py --machine pc-q35-7.2 \
  --reference build-m54-speed-ref --optimized build-m54-speed
```

The reference uses the M54.1 whole-buffer clear and per-page bytewise
initialization. Both profiles use the byte-identical native fixture
ELF. For each sector geometry the harness alternates which variant
runs first, and reports the median and observed range over 12
samples per variant. Timed intervals include the console round trip
and exclude firmware startup. They measure QEMU TCG on one host, not
physical NVMe or CPU performance.

The host test compares exact bytes over short, unaligned transfers,
poisons mapped pages before verifying BSS and both kinds of page
slack on reload, and puts canaries next to a cross-arena anonymous
mapping. The guest tests still exercise isolation, map limits,
revocation and cold recovery on both emulated sector sizes. A
separate same-host rebuild checks exact native ELF and EFI bytes.
The existing Luau ELF is unchanged; this is a native ABI optimization,
not a native build of Luau.

See the [measurements and test evidence](../../evidence/m54-speed/verification.txt).
