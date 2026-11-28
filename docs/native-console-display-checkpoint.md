# Native console and display checkpoint

## What is implemented

The x64 controller (`eidolon>`) and native ring-3 Luau (`luau>`) echo
serial input by default. Backspace and Delete erase one accepted column,
and Enter emits one CRLF for CR, LF, or CRLF input. Terminal-emulator local
echo should be off. At the controller, `echo off` disables guest echo
for the current boot and `echo on` restores it. This is not a password
mode; boot diagnostics and program output are unaffected. The standalone
broker uses the same validation. Ordinary commands still have a 255-byte
limit; excess input is refused, not truncated. ESC, tabs, other unsupported
controls and high bytes reject the entire line and are reported as hex.
CR/LF still ends a line, and backspace and DEL still edit command lines.
There is no cursor movement, history, UTF-8 editing, or bracketed paste yet.

To enter a larger program on the serial console:

```text
eidolon> eid
luau> :paste game.luau
local a = 2
return a + 3
:end
luau> :quit
eidolon> commit
eidolon> eid
luau> :run game.luau
```

`:paste` accepts printable ASCII only, normalizes line endings to LF,
and appends a final LF for each accepted line. A source line may be up to
4095 bytes and the normalized source may be up to 64 KiB. A source line
starting with two colons is unescaped by removing one colon, so
`::end` and `::cancel` store literal `:end` and `:cancel`.
`:cancel` drops the current input buffer. Invalid or excessive input is
drained through `:end` or `:cancel` and creates no draft, even when the
ASCII paste header has a missing or overlong destination. A header containing
an unsupported byte is rejected as an entire command and does not enter
paste mode. Once in paste mode, a rejected line cannot act as a terminator;
a later valid `:end` refuses staging, and a valid `:cancel` still cancels.
At the multiline
`...>` prompt, it also discards the paste and preserves the unfinished
expression. The input is not evaluated
during paste: it is staged through the normal scoped filesystem, sent
in chunks of at most 4 KiB, and sealed. Only the controller can publish.
A successful paste starts its own draft; it does not replace an open or
sealed transaction. `:run` reads published source. Sandboxed RAM and
compiler quotas are unchanged. The 1 MiB proposal is not implemented.

The separate `display-probe` image now captures the active linear GOP
mode in the seed, then draws a static 3×3 board after ExitBootServices.
It handles both canonical 32-bit GOP channel orders, uses the presented
row pitch, refuses unsuitable modes or known RAM overlap, and leaves
serial boot available without a display. It runs on the initial x64
boot mapping, before worker address spaces. It is an opt-in proof, not
the native Luau image or a general-purpose graphics service. It does not
map video RAM into a guest and does not build software windows or handle
input. This is not a real-hardware graphics compatibility claim.

## Verification

```sh
make -j12 MACHINE=pc-q35-7.2 check-guest-native-console check-display-probe \
  check-guest-native-source check-guest-native-promotion
```

The console test inspects raw serial bytes and independently exports the
published bytes from the disk image. Its cold-boot run does not reuse
Luau state. The display test waits for QEMU to acknowledge screenshot completion, then
compares the actual screenshot pixels,
not a framebuffer shadow or a serial-only completion message, and
also boots without VGA. These are focused local checks, not a new full
release-gate or GitHub Actions result.

## Next

1. Connect a validated display descriptor to a capability-scoped surface
   service, with bounded drawing requests and accounting for its backing.
   Keep the scanout address out of worker mappings.
2. Expose the minimum draw/present API to native Luau, and prove a
   keyboard-operated Tic-Tac-Toe session before adding mouse input,
   a compositor or blocking waits.
3. Use the actual workload to decide if a source limit above 64 KiB needs
   a larger compiler arena or better import/edit tooling first.
