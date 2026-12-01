# M100: Receipt times, the kernel log and the local console

[Project status](../PROJECT-STATUS.md) · [Lifecycle states](lifecycle-states.md) · [Future systems plan, wave 1](future-systems-plan.md#dependency-order)

This milestone takes the four small wave 1 items of the future systems plan
together:

- **Receipt times:** commit receipts record when they were staged
  (section 7, milestone 3).
- **Lifecycle vocabulary:** one set of state names for bindings,
  capabilities, services and operations, with conformance tests (F3,
  milestone 1 and the start of milestone 2). It has
  [its own note](lifecycle-states.md).
- **The kernel log:** an in-memory ring of timed status lines that can be
  saved to EidolonFS (section 13, milestones 1 and 2, and part of 4).
- **The local console:** the firmware framebuffer as a text terminal and
  a PS/2 keyboard as an input, so the native image is usable without the
  serial line (section 10, milestone 1; section 6, milestones 1 and 2).

Everything here is in the native images (`guest-native-*`). The bootfs
trial kernels and the separate probe images are unchanged.

## Receipt times

The receipt ledger (`/system/native-fs-receipts`) is now version 2: tag
`EIDNFS2`, an 8-byte floor, then 56-byte records, each with the wall-clock
time at which the receipt was staged (UTC nanoseconds, 0 for unknown) after
the request ID, generation and digest. Version 1 ledgers are still read;
their records get time 0, and the next commit rewrites the ledger as
version 2.

The floor and the newest key together are the ledger's bound: every ID at
or below it is spent (retired unless its record is retained). A new ID must
lie within `NF_RECEIPT_WINDOW` (2^32) above the bound; automatic numbering
uses bound + 1.

`commit ID` and `receipt ID` replies gain two fields:

```text
EIDOLON_NATIVE_FS_RECEIPT id=0000000000000009 generation=0002 state=committed time=2033-03-04T05:06:09Z
EIDOLON_NATIVE_FS_ABSENT id=0000000000000007 generation=0000 state=failed
```

`state` is the operation's lifecycle state. An absent receipt above the
bound reads `failed` (safe to retry); a retired one reads `unknown`.

Rollback keeps lost receipts unknown. When mount falls back past a damaged
bank that may have held a newer publication, at most one publication was
lost, and it staged at most one receipt, inside the window above the
surviving bound. That window is reported as spent, so those IDs read
`unknown` (never `failed`) and cannot be committed again. Every publication
that overwrites the damaged bank first raises the ledger's floor over the
window in the same draft: a receipted commit does so while staging, and
any other commit, including accept-surviving, does so through the
EidolonFS rollback-fence hook (`efs_set_rollback_fence`). The uncertainty
therefore survives the reboot that clears the mount flag. A version 1
ledger predates the window, so rolling one back spends every ID; a ledger
that cannot be read at that point is replaced by an empty one whose floor
spends every ID. `time` is shown only for a
receipt that exists, and says `unknown` for records from a version 1
ledger or a boot without a valid wall clock. As with EidolonFS timestamps,
a receipt's time is a record. The generation still decides order.

## The kernel log

The native kernel keeps a ring of 256 entries. Each entry has:

- a sequence number, counting from 1 at each boot;
- monotonic and wall-clock time;
- a subsystem: `kernel`, `clock`, `entropy`, `storage`, `receipts`,
  `console`, `keyboard`, `display` or `log`;
- a level: `debug`, `info`, `warn` or `error`;
- one line of text, up to 120 bytes, marked if it was cut.

When the ring is full, the oldest entry is overwritten. The loss shows as
a gap between the first sequence number and 1.

**What is logged.** Entries are captured from the serial byte stream, so
the log and the serial line carry the same text. The kernel wraps the
lines that report state:

- the boot clock and entropy reports;
- the log, display and keyboard reports;
- publications and refused publications;
- `namespace enable` and `timestamps enable`;
- commit receipts;
- guest revocations and faults;
- log saves;
- keyboard layout changes.

Every controller command is also logged, at `debug`. Command output and
program output are not logged.

The serial line is still where output goes first; the log is one
consumer of it, not yet its source.

**Formats.** `log [N]` prints the newest N entries (default 20) in the
persisted format, then a trailer:

```text
boot=96c0edb17eb8ff4c seq=5 mono=0.007194533 wall=2031-07-08T09:10:13Z keyboard.info EIDOLON_KEYBOARD ps2 ready layout=us
log end next=15 first=1
```

`boot` is a 64-bit identifier drawn from the entropy source at boot (or
from the TSC and clock without one). It separates boots in a saved log.

**Persistence.** `log save` appends the entries not yet saved in this boot
to `/system/log`, keeps only the newest whole lines that fit in 64 KiB,
and publishes the result as one generation. The bound is enforced on every
save, so retention rotates atomically, like receipts. A save:

- is fenced like other controller maintenance: it is refused while a worker
  draft is pending or storage is unavailable;
- reports `EIDOLON_LOG_SAVED through=SEQ bytes=N generation=G`, where
  SEQ is the last entry saved (the `log save` command itself is logged
  first, so every save has at least one new entry).

`log saved [N]` prints the newest N saved lines. `log autosave on` makes
`reboot` record a `reboot requested` entry and save first; it is off by
default and lasts for the boot. The saved file is plain text that the host
inspector can export, and the Q35 test checks that the host's copy agrees.

**Not done yet:**

- The log is captured, not structured at the call site: the text is the
  serial line, and levels come from the call site's wrapper.
- Verbosity is not configurable; it waits for settings (section 4).
- Logs are saved on request, not continuously. A crash loses entries since
  the last save; crash dumps (section 13, milestone 3) are separate work.
- Luau cannot read the log yet.

## The local console

**Display.** Before ExitBootServices the seed records the console GOP
mode in the handoff, as the display probe did. The kernel accepts it only
when:

- the pixel format is RGB or BGR with 32 bits per pixel;
- the framebuffer is 4-byte aligned;
- it does not overlap any memory-map range other than reserved or MMIO;
- a mapping can be made (address width, and a PAT entry for
  write-combining or uncached).

It reports one of:

```text
EIDOLON_DISPLAY console cols=160 rows=61 mode=1280x800 cache=uc-
EIDOLON_DISPLAY refused mode=WxH
EIDOLON_DISPLAY none
```

The console is a grid of 8×13 cells using the X.Org misc-fixed 8x13 font,
which is in the public domain. It covers printable ASCII and Latin-1, so
`£` draws; anything else draws as a box. `tools/gen_console_font.py`
generates `src/console_font.h` from the font file and records its
provenance.

Every byte sent to the serial line is also fed to a terminal model that
understands what the kernel and its line editor send:

- CR, LF, backspace and tab;
- UTF-8;
- save and restore of the cursor;
- erase to end of line and to end of screen, and clear screen;
- cursor movement;
- reverse video, which the line editor uses to highlight refused bytes.

Lines printed before the screen existed are replayed from the log, so the
screen starts with the clock report like the serial line does. The screen
scrolls, and shows a block cursor.

Drawing is deferred. The model records which rows changed, and the kernel
redraws them while it waits for input. It also redraws at most about 20
times a second while a program prints without waiting. Each redraw maps
the framebuffer through a private 2 MiB window in a copy of the current
page tables, with interrupts off, and restores the original tables after.
The mapping code is shared with the display probe (`src/display.c`).

**Keyboard.** The seed also records whether the FADT advertises an 8042.
The kernel uses the keyboard only if it was advertised and the controller
is idle with its first port enabled and translating. The kernel never
reconfigures the controller. This is the M26 rule, and the check is now
shared with that image (`src/i8042.h`). The report is
`EIDOLON_KEYBOARD ps2 ready layout=us`, or `ps2 refused`,
`ps2 not-advertised`, or `ps2 not-probed`.

Keys are decoded from scan code set 1 into the bytes a serial terminal
would send. That way the keyboard and the serial line feed one input
stream and the same line editor, with the same rules:

- Shift, Caps Lock, Ctrl (control bytes) and Alt (an ESC prefix);
- Enter, Backspace, Tab and Escape;
- the arrows, Home, End, Insert, Delete, Page Up and Page Down as xterm
  sequences (the editor ignores them, as it does on serial);
- the keypad as digits and operators.

`keyboard layout uk` and `keyboard layout us` select the layout. The UK
layout gives `£` on Shift-3, swaps `"` and `@`, and adds `#`, `~`, `¬` and
the extra ISO key; AltGr-4 gives `€`. Because the line editor accepts only
printable ASCII, `£` is shown and then refused at Enter, exactly as it is
when it arrives over serial. The layout lasts for the boot.

The keyboard is polled while the kernel waits for input, as the serial
line is. Function keys, Num Lock state, and key events for Luau are not
handled yet.

## Checks

| Check | What it proves |
| --- | --- |
| `check_lifecycle` (host) | See the [lifecycle note](lifecycle-states.md). |
| `check_log` (host) | Capture and nesting, truncation, control bytes, ring wrap and its sequence gap, the line format, and bounded persistence keeping only whole lines. |
| `check_fb_console` (host) | The terminal model: wrapping, scrolling with a saved cursor, the editor's redraw sequences, reverse video, UTF-8 and placeholders, tab, cursor addressing and clamping, and 100,000 random bytes without overrun. |
| `check_keyboard` (host) | Set 1 decoding with Shift, Caps Lock, Ctrl, Alt, extended keys, fake shifts and Pause; US and UK layouts including `£`, `¬`, `€` and `¦`; 200,000 random bytes. |
| Q35 receipts (`check-guest-native-time`) | A version 1 ledger reads as committed with time unknown; a new commit is stamped within the RTC window; the host reads a version 2 ledger with the old record carried over. |
| Q35 log (`check-guest-local-console`) | Boot entries in order with one boot identifier, increasing monotonic times and wall times in the RTC window; commands logged; a save refused while a draft is pending; saves append only new entries; autosave before reboot; the next boot reads the saved lines, and the host's copy of `/system/log` agrees. |
| Q35 console (`check-guest-local-console`) | With `-device VGA`: keys sent through QEMU's PS/2 keyboard run `time`, after Backspace and an arrow. Ctrl-U clears a line, and Shift gives capitals. The UK layout's `£` reaches the editor as `C2 A3`. A screenshot is read back cell by cell against the font, and must show the same lines the serial line carried, ending at the prompt. |

The existing console, display-probe and probe-shell checks still pass on
the shared code.
