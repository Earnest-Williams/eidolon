# Native console and display checkpoint

> **Update (M100):** the same console now also runs on the GOP framebuffer,
> and a PS/2 keyboard feeds the same line editor. See
> [M100](history/time-logs-console-m100.md). The editing rules below apply to both.

## What is implemented

The x64 controller (`eidolon>`) and native ring-3 Luau (`luau>`) echo
serial input by default. Turn off terminal-emulator local echo, and use
an ANSI/UTF-8 terminal. Controller commands `echo off` and `echo on`
toggle guest editing and input echo for the current boot. This is not a
password mode: boot diagnostics and program output are unaffected.

With echo on, unsupported bytes stay in the edit buffer. A complete UTF-8
character displays in reverse video. Malformed bytes, controls, direction
markers, zero-width format characters and nonspacing marks display as
highlighted hex. The kernel owns the prompt text for initial display and redraw. Enter on such a line rings the bell, reports
the first unsupported character's bytes and 1-based byte position, then
redraws the same prompt and line. It does not dispatch the command.
Backspace and DEL remove a complete UTF-8 character, a tab or one invalid
byte. Ctrl-U clears the line. Terminal escape keys such as arrows ring the
bell and insert nothing. The x64 PC timer gives the next byte about 100 ms
to arrive; bare Escape then releases the editor. Sequences with gaps
longer than the timeout cannot be framed reliably. There is no cursor
movement, history or completion.
A real tab can be inserted in leading indentation and reaches the parser
unchanged; elsewhere Tab rings the bell and is reserved for completion.

**Redraw limitation:** if a line wraps and scrolls the saved insertion
point off the screen, a subsequent backspace or Ctrl-U can redraw in the
wrong visual position. The edit buffer and refusal checks are unaffected.
Use a wider terminal or `:paste` for long source lines. Redraw does not
currently negotiate terminal size or cursor position.

Commands still have a 255-byte limit, and an overflowed line is never
executed as a truncated prefix. With echo on, each key past the limit
rings the bell and is not inserted. Enter then refuses the line, reports
how many bytes were not inserted, and redraws it, so a terminal paste whose
tail did not fit cannot run its prefix. Backspace, DEL or Ctrl-U clears
that state, and the edited line then submits exactly as displayed. With
echo off, an overflowed line is refused and drained as before. CR, LF and
CRLF terminate one line. With
echo off (including the standalone broker), unsupported input, including
tabs on command lines, is reported and drained without dispatch. This
does not add non-ASCII filenames: the current filesystem still refuses
them rather than rewriting them. See the [namespace design](eidolonfs-namespace-design.md)
for the later UTF-8 namespace.

To enter a larger program on the serial console:

```text
eidolon> eid
luau> :paste game.luau
local a = 2
return a + 3
:end
luau> :run game.luau
5
luau> :commit
EIDOLON_PUBLISH_REQUEST the worker asks to publish its sealed draft
publish? [y/N] y
...
published
luau>
```

`:paste` accepts printable ASCII and literal tabs. A tab is stored and
echoed as byte 0x09; the terminal handles its expansion. Line endings are
normalized to LF, with a final LF for each accepted line. A source line may be up to
4095 bytes and the normalized source may be up to 64 KiB. A source line
starting with two colons is unescaped by removing one colon, so
`::end` and `::cancel` store literal `:end` and `:cancel`.
`:cancel` drops the current input buffer. Invalid or excessive input is
drained through `:end` or `:cancel` and creates no draft, even when the
ASCII paste header has a missing or overlong destination. A header containing
an unsupported byte does not enter paste mode: the interactive editor
asks for a correction, and echo-off input is refused outright. Once in paste mode, a rejected line cannot act as a terminator;
a later valid `:end` refuses staging, and a valid `:cancel` still cancels.
At the multiline
`...>` prompt, it also discards the paste and preserves the unfinished
expression. The input is not evaluated
during paste: it is staged through the normal scoped filesystem, sent
in chunks of at most 4 KiB, and sealed. Only the controller can publish.
A successful paste starts its own draft; it does not replace an open or
sealed transaction. `:run` reads the shell's draft when it has one, so
pasted source runs before publication; otherwise it reads published source.
`:commit` asks the console to publish; declining keeps the draft. Sandboxed RAM and
compiler quotas are unchanged. The 1 MiB proposal is not implemented.

The separate `display-probe` image captures the active linear GOP mode in
the seed and draws a static 3×3 board after ExitBootServices, clipped to
the actual screen. The descriptor must be 32-bit RGB or BGR, have nonzero
geometry and a stride of at least its width. The full stride-by-height
span must fit inside the firmware-reported allocation without integer or
address wrap; it cannot overlap RAM or another non-MMIO firmware allocation.
There are no fixed width, height, stride, minimum-size or 4 GiB cutoffs.

The resident kernel copies the active boot root into a private page-table
root, retains its boot mappings for code and stack, and explicitly maps
the framebuffer into a supervisor-only sliding 2 MiB virtual window with
4 KiB pages. It does not dereference the framebuffer's physical address or
depend on a framebuffer identity mapping. It uses an existing PAT
write-combining entry when present, otherwise UC− so a firmware
write-combining MTRR can still take effect. Strong UC is a last resort
when neither PAT entry is available. The probe identifies the chosen mapping and physical base in the serial log.
After drawing it fences writes and restores the original boot root. This
is an opt-in proof, not a graphics service, and no worker maps scanout.

## Verification

```sh
make -j12 MACHINE=pc-q35-7.2 check-guest-native-console check-display-probe \
  check-guest-native-source check-guest-native-promotion
```

The console suite verifies raw serial editing and refusals with both
512-byte and 4 KiB NVMe. It exports the independent on-disk bytes for a
tab-indented script and for the 64 KiB source limit, then runs both after
a cold boot. The display suite waits for QEMU to complete the screenshot,
checks actual pixels, and also checks headless serial/PCI fallback.
Both targets are registered in the release gate.

The ordinary Q35/OVMF run selected 1280×800 at physical `0x80000000`
with UC− in PAT. A separate test-only build used Bochs with 128 MiB
VRAM and explicitly selected OVMF's 7680×4320 GOP mode before capture.
The same post-boot drawing path passed pixel checks at that resolution,
including the bottom-right pixel. The ordinary build does not change
the active firmware mode. Scanout above 4 GiB, effective hardware WC,
and physical machines remain untested. See [verification](../evidence/native-console-display/verification.txt)
for the exact revision and suite results.

## Next

1. Connect a validated display descriptor to a capability-scoped surface
   service, with bounded drawing requests and accounting for its backing.
   Keep the scanout address out of worker mappings.
2. Expose the minimum draw/present API to native Luau, and prove a
   keyboard-operated Tic-Tac-Toe session before adding mouse input,
   a compositor or blocking waits.
3. Use the actual workload to decide if a source limit above 64 KiB needs
   a larger compiler arena or better import/edit tooling first.
