# M94: brokered native Luau is the default

Build `make guest-native-source`. The serial controller now announces
`EIDOLON_NATIVE_STORAGE brokered receipts=rolling-64`. This is the same
build as `guest-native-broker-fs` with the same build options. Bare
`make` still selects the small discovery-only seed, not the Lua image.

The worker opens a scoped draft, makes changes, and seals it. After exit
the controller alone publishes with `commit ID` or bare `commit`.
If the reply is lost, query with `receipt ID` after recovery. M93's rolling
window retains the latest 64 records and rejects old missing IDs; an old
missing ID is not evidence of successful publication. Controller package
maintenance still has its own publication protocol. EidolonFS is resident.

## Explicit fallback

`make guest-native-direct` rebuilds the former direct dispatch profile.
It announces `EIDOLON_NATIVE_STORAGE direct no-broker-receipts`. There
is no automatic fallback on broker failure. The direct profile has the
old commit behavior but no receipt query; never use it to guess or retry
an uncertain brokered commit. Use it to inspect an intact volume, then
return to the brokered image for recovery. Prefer a copy for diagnostic
work that might write. A rollback of the disk itself is a separate event
and does not prove continuity of the broker's receipt history.

## Evidence

On 512-byte and 4 KiB QEMU NVMe, the promotion test commits via the
default target, cold boots the explicit fallback and reads the same file
without changing the disk, then returns to the default and resolves the
original ID without another publication. It separately proves the
fallback's old commit semantics on a disposable legacy image. It also
checks that the two brokered target binaries match byte for byte.

```sh
make MACHINE=pc-q35-7.2 check-guest-native-promotion
```

The existing native source and package suites now run on the brokered
default as well. Step 4 is integrated for the reference Q35 native
profile. The separate M90 journal and standalone fixtures remain
separate. No physical hardware was tested.
