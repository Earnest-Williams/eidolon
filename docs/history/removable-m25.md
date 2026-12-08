# Milestone 25: removable x64 discovery and native display gate

This is the first candidate for a read-only physical smoke test. It is not
the M24 virtual disk and does not use the Q35-specific VirtIO driver,
emulated watchdog, or reset port. It is not a bare-metal release or an
installer. Do not deploy the Q35 trial disks on a physical PC.

## Package and commands

```sh
make OUT=build-m25 removable
make OUT=build-m25 check-removable
```

That produces `removable/EFI/BOOT/BOOTX64.EFI` and
`removable/EIDOLON.BIN`. Use precisely these two files, with the same
SHA-256 on each physical system being compared. The default x64 removable
path and firmware protocols are defined by [UEFI boot manager](https://uefi.org/specs/UEFI/2.10/03_Boot_Manager.html),
[console protocols](https://uefi.org/specs/UEFI/2.10/12_Protocols_Console_Support.html)
and [media access protocols](https://uefi.org/specs/UEFI/2.10/13_Protocols_Media_Access.html).

- `probe` displays live CPU bits and the firmware-reported boot storage transport.
- `check` uses UEFI Simple File System to open only the named file on
  the volume from which the seed booted, in read mode. It requires exactly
  4,096 bytes and checks the content against the packaged expected SHA-256
  and CRC32C. The hardware CRC32C routine is selected only if its CPU
  bit is present and it passes a conventional vector and the actual file
  comparison. Otherwise the scalar routine is used. Hardware SHA is
  reported, not used. Nothing is benchmarked.
- `native` explicitly exits boot services and uses a private stack to draw
  a proof screen by writing directly to a validated GOP framebuffer.
  It displays the storage verdict gathered before handoff. Firmware input
  ends; the native code parks and a reset returns to the normal boot flow.
  There is no post-exit keyboard, post-exit storage driver, installer, or
  update loop in this image. If no compatible framebuffer exists,
  the command refuses to hand off.
- `exit` returns to the firmware without attempting to start an OS.

The application does not write to storage, change the firmware boot
order, change variables, or enumerate files on internal drives. It does
report a count of handles advertising firmware Block I/O. Firmware itself
may have its normal boot bookkeeping behavior. This build is unsigned;
do not weaken firmware policy merely to run a test.

## Evidence and next physical gates

OVMF boots identical seed bytes on QEMU Q35/SATA with SSE4.2 available and
i440fx/xHCI USB with SSE4.2 masked. Both accept four interactive commands,
match the same expected file digest, select different CRC32C bindings and
leave their boot files unchanged. A same-length altered payload fails
both automatic and interactive checks. Two separate Q35/GOP tests capture
the native framebuffer after ExitBootServices, differentiating verified
storage from a missing test file. Those tests are emulation, not physical
validation.

When two explicitly available machines can be tested using their one-time
boot menu and noncritical removable media, record per machine: self-reported
model and UEFI configuration, exact artifact hashes, firmware startup/probe
output, test-file result, chosen checksum path and why, native screen
result, and safe return to their usual boot path. If the same path wins on
both, report it honestly and find a genuinely differing capability; do not
mask bits on physical machines to claim an untuned difference.

A physical finish requires more than this gate: a post-firmware working
shell on both machines and a storage/update implementation with independently
verified trial state, exit and rollback on explicitly disposable media.
Prototype boots do not authorize changing boot policy, rebooting someone
else's active system, or writing to any internal disk.
