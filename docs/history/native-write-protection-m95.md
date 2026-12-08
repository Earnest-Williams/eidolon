# M95: write-protected EFI boot and NVMe publication refusal

The reference native Luau image boots from an OVMF-readable write-protected
EFI volume on virtio-blk and uses its standard restartable broker to access
an NVMe namespace. No guest fault fixture or special production profile is
enabled. QMP independently checks that the ESP and, when required, the
state namespace are actually opened read-only. QMP uses local named pipes
so the test does not need a network or Unix socket.

On both 512-byte and 4 KiB NVMe logical sectors, the test uses four fresh QEMU
processes on the same disposable namespace:

1. With NVMe writable, commit known bytes and receipt 71 at generation 2.
2. With NVMe opened read-only, read those bytes and receipt, seal a new
   draft, and request commit 73. The NVMe write command fails, and the
   controller must not acknowledge publication. The full NVMe image hash
   must be unchanged.
3. Cold boot with NVMe still protected. Verify the original bytes,
   generation and receipt, confirm that receipt 73 is absent, and recheck
   the full image hash.
4. Reopen the same namespace writable. The same intended commit succeeds
   at generation 3. Inspect the resulting bytes and two receipts off-guest.

The reference emulator reports a generic command error on the failed write,
not a positive read-only capability or proof that a successful Flush means
the namespace is writable. Native Luau conservatively reports
`QUERY_REQUIRED`; a cold receipt lookup resolves the outcome. This is an
emulator check and does not establish behavior on physical controllers or a
new unwinder/toolchain.

Run `make MACHINE=pc-q35-7.2 check-guest-native-write-protection`. The
[release register](../release-register.json) checks both sector profiles.
See [focused evidence](../../evidence/m95-native-write-protection/verification.log).
