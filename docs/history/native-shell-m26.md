# Milestone 26 candidate: native keyboard and framebuffer shell

The candidate extends the read-only M25 removable seed. It is not a
writable trial image, a UEFI USB driver, or a result from a physical boot.

The optional firmware command `native` first validates a GOP framebuffer
and reads the ACPI 2+ XSDT/FADT. Only a checksummed FADT with the IA-PC
8042-present bit allows native I/O at ports 0x60/0x64. The actual port
operations occur after ExitBootServices and the switch to Eidolon's stack.
The driver performs a bounded controller configuration read and accepts
only an enabled first port with scan-code translation. It does not change
the keyboard mode, send device commands, arm a watchdog, or write storage.
If the controller is absent, times out, or is in an unsupported mode, the
native screen reports NO PS INPUT and parks. An ordinary USB keyboard
does not necessarily work even if it worked before ExitBootServices.

The supported commands are HELP, FACTS, CHECK, CLEAR and PARK. Input is
an unshifted Set 1 alphabet, case insensitive by design, with Return,
Backspace and Escape. FACTS reports the SHA-256 path selected from live
evidence before handoff. CHECK displays the result of that earlier
read-only test; it does not reread the disk. PARK stops in the native
image. Return to the usual boot process via an externally controlled
reset; nothing here attempts to reset or reconfigure a physical machine.

```sh
make OUT=build-m26 check-probe-host
make OUT=build-m26 check-native-shell
```

The first target runs the real parser, native drawing and controller code
against synthetic ACPI tables and modeled port I/O (only privileged I/O
and HLT are substituted). The second requires Clang, lld-link, QEMU and
OVMF. It uses the same seed bytes on Q35/SATA and Q35/xHCI boot media,
types HELP, FACTS and PARK using QEMU's PS/2 keyboard, checks native
framebuffer pixels, and checks that the boot files are unchanged. Legacy
i440fx still passes UEFI console and native display tests; its revision-1
FADT has no 8042-present flag, so the native shell safely does not use it.

The original host checks are preserved in the M26 evidence. The subsequent
M27 run verifies the live guest handoff and keyboard on Q35 using the
restored Clang/lld and QEMU/OVMF toolchain. See the M27 test record for the
exact outcomes. No physical-machine testing was performed.
