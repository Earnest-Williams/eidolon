# M101: Interrupt-driven input, key events, settings, log-first output and crash dumps

[Project status](../../PROJECT-STATUS.md) · [M100](time-logs-console-m100.md) · [Future systems plan](../future-systems-plan.md)

M101 closes the five gaps M100 left open:

- the keyboard was polled;
- Luau programs got no key events;
- the layout was a console command because there were no settings;
- the log copied lines from the serial stream instead of being their
  source;
- nothing was saved when the kernel crashed.

It touches F1 (interrupt routing) and plan sections 4 (settings), 6
(keyboard) and 13 (logging and crash dumps). Everything is in the native
images. The bootfs trial kernels only gain the EidolonFS reader change.

## Interrupts (F1, first step)

**MADT.** Before ExitBootServices the seed of a console image reads the
MADT and records in the handoff:

- the local APIC address;
- the I/O APIC that covers GSI 0;
- the ISA interrupt source overrides.

The reader refuses a table that has any of:

- a bad checksum or length;
- an entry running past the table;
- an override for a bus other than ISA, or for a source above 15;
- two overrides for one source;
- no I/O APIC.

Host tests drive each refusal.

**Routing.** After the IDT is installed, the kernel routes:

- ISA IRQ1 (keyboard) to vector 65;
- ISA IRQ4 (COM1) to vector 66.

Each goes through the I/O APIC to the boot CPU, with the polarity and
trigger mode from the override, or edge and active high by default. Before
routing, the kernel checks that the local APIC is at the address it
already uses and that the I/O APIC is outside RAM in the memory map. It
masks every other pin. COM1's receive interrupt is enabled in the UART (and
OUT2, which gates it).

The keyboard is routed only if the firmware left the 8042's IRQ1 enabled
(configuration bit 0). The kernel still never reconfigures the controller.

Only **edge-triggered** ISA routes are used. In kernel mode the idle wake
only sends the end-of-interrupt, without draining the device, so a
level-triggered line would fire again at once. An override that makes IRQ1
or IRQ4 level-triggered therefore leaves that source polled (`serial=polled
(level-triggered)`). Q35 reports both as edge, so this path is covered by a
host test of the rule, not on hardware.
The report is one of:

```text
EIDOLON_INTERRUPTS ioapic=fec00000 entries=24 keyboard=irq gsi=1 serial=irq gsi=4 idle=hlt
EIDOLON_INTERRUPTS polled reason=no-madt
```

Without a valid route, input is polled exactly as in M100.

**Idle.** When every input source can raise an interrupt, the line editor
sleeps in `HLT` instead of spinning. The check for pending input and the
`HLT` run with interrupts off, and `STI`'s one-instruction shadow covers
the `HLT`, so input that arrives in between still wakes it. On Q35 under
TCG an idle prompt now costs QEMU about 0.01 of a CPU, down from a whole
one.

**Delivery.** The kernel runs with interrupts off, so device interrupts
reach it in two ways:

- In kernel mode they can only arrive at an idle `HLT`. The trap entry
  sends the end-of-interrupt, counts the wake and returns. Any other
  kernel-mode trap is a fault (see crash dumps below).
- In ring 3 they end the program's slice like the timer does. The run
  loops service the device (the keyboard byte is read and decoded now),
  send the end-of-interrupt, and resume the same program. This is not
  charged to its request budget.

`interrupts` shows the routes and how many wakes and ring-3 exits each
source caused.

## Key events for Luau (section 6, milestone 3)

The decoder now completes a key event for every make and break code, other
than Pause and the fake shifts around navigation keys. Each event carries:

- the set 1 code, plus 0x100 for E0 keys;
- down or up;
- the modifiers;
- the text the key typed (UTF-8; none for releases, controls or escape
  sequences).

A native Luau program gets a `keyboard` library:

| Call | Result |
| --- | --- |
| `keyboard.capture(on)` | `true` when a keyboard is present. While captured, keys become events for the program instead of text for the line editor. |
| `keyboard.next(ms)` | The next event, waiting up to `ms` milliseconds (0 to 60000), or `nil`. An event is `{key="a", code=30, down=true, text="a", shift=false, ctrl=false, alt=false, altgr=false}`. Keys are named by their US unshifted character, or as `enter`, `left`, `f1`, `kp7` and so on. |
| `keyboard.layout()` | `"us"` or `"uk"`. |

The queue holds 64 events; past that, new events are dropped. Capture ends
when the session does, so a program cannot keep the keyboard from the
console. A wait sleeps in `HLT`, with a short local APIC timer one-shot so
the deadline is noticed. Any tick that expires as the timer is stopped is
taken in kernel mode, so it cannot end the program's next slice.
Package health checks get no keyboard.

## Settings (section 4)

`src/settings.c` is milestone 1's model:

- typed keys, each with a default, a range or a set of names, and a
  description;
- three levels (system, sandbox and document);
- resolution to the nearest explicit value walking up from a level, else
  the default;
- a lower level can always override a higher one. The plan leaves locking
  as an open decision, and there is none.

Host tests cover inheritance, overrides, defaults, parsing, ranges and the
store form.

Only the **system** level has a store today. Sandboxes need CoW
workspaces, and documents need per-object settings. The store is
`/system/settings`, one `key=value` line per explicit value. The keys are:

| Key | Values | Default |
| --- | --- | --- |
| `keyboard.layout` | `us`, `uk` | `us` |
| `log.autosave` | `on`, `off` | `off` |
| `log.console` | `debug`, `info`, `warn`, `error` | `info` |
| `log.save_bytes` | 4096 to 65536 | 65536 |
| `model.wait_seconds` | 1 to 3600 | 300 |

The console commands are:

- `settings`, which lists every key with its value and level;
- `set KEY VALUE`;
- `unset KEY`.

`keyboard layout uk|us` and `log autosave on|off` are now shorthands for
`set`.

A change is validated, then published as a controller change. It is fenced
like other maintenance (refused while a worker draft is pending or storage
is unavailable), and applied only once it is published. Every change is
logged with what it was and who made it, which is milestone 3, the audit:

```text
EIDOLON_SETTING keyboard.layout=uk level=system was=us by=controller generation=0003
```

At boot the store is read after mount and applied. The boot report is
`EIDOLON_SETTINGS system=N ignored=M`, or
`EIDOLON_SETTINGS defaults reason=unreadable`. Lines this build does not
load are kept verbatim when it rewrites the store, so a newer build's
settings survive an older one: a key this build does not know, and a known
key with a value it cannot parse (such as a layout added later). A line is
dropped only when the rewrite supersedes it: `set` or `unset` of that key,
or a valid explicit value for it written by the same rewrite. If the kept
lines cannot fit, the rewrite is refused as `too-large` rather than
dropping them.

## The log is the source (section 13, milestone 1)

In M100, status lines went to the serial line and the log copied them. Now
the order is reversed. While a log entry is open, the bytes a status line
prints go to the log. When an entry is committed, a sink renders it to the
serial line and the screen. The rule is:

- An entry logged while a controller command runs is always shown, because
  it is that command's reply.
- Other entries (the boot reports, background events) are shown only at or
  above the `log.console` level. Below it they are still logged.

`set log.console debug` shows the logged command lines too. At `warn`, the
info-level boot reports after the settings load are in `log` but not on
the screen.

Log lines are now up to 240 bytes, so no status line is cut. A longer line
is shown and saved with ` [truncated]`.

## Crash dumps (section 13, milestone 3)

**Decision (plan decision 14):** a reserved raw area, not EidolonFS
alone. A dump must not depend on the filesystem, which may be what failed.

**Format.** The incompatible feature bit `0x20` reserves 16 blocks (64
KiB) that the filesystem never allocates:

- just below the pin area;
- or just below the last superblock, on a volume without pins.

Pins stay where they were. The mount rules are:

- the feature may be gained between the two banks, never lost;
- older readers refuse the volume;
- the host inspector reports the area and decodes a dump in it.

`mkefs.py --crash-area` reserves the area at format time.

`crash enable` adds the area to an existing volume in place, as a draft
with no other change. It is refused (`area-in-use`) while any retained
root, pin or lease owns a block in the area. Moving data out of the way is
not attempted.

The allocation boundary follows committed state. An enable draft
allocates below the area, but discarding it restores the committed
boundary, so retries reserve nothing extra. Recovery keeps a reservation
it cannot rule out. If the first root with the area is damaged and the
older root mounts in its place, any superblock that declares the feature
keeps the area reserved. The next publication writes the feature back,
unless a retained tree already reaches into the area; then the area stays
reserved in memory only.

**The fault path.** Any trap in kernel mode that is not a device wake is a
fault. Examples are an invalid opcode, a page fault, a general protection
fault, or an unexpected vector. A double fault arrives on its own IST
stack, so a kernel stack overflow is caught too. The trap entry saves the
full register frame, moves to a dedicated 16 KiB stack and calls
`gu_crash`, which:

1. disables logging and framebuffer mirroring on the serial path;
2. collects the boot identifier, trap registers (including the saved stack
   pointer, without dereferencing it), and up to 32 recent log entries;
3. writes the dump to the published crash area through the device's own
   write and flush, not through EidolonFS. The text goes first and the
   checksummed header last;
4. prints the dump on serial, reports whether it was saved, and resets
   the machine. A nested fault requests a reset without using the console.

A recovery hint may keep blocks out of the allocator, but it does not
expose them for raw crash I/O until a mounted root publishes the area.

**The next boot** reads the header after mount. A valid dump is published
as `/system/crash/BOOT` (the crashed boot's identifier), and then the
header is cleared:

```text
EIDOLON_CRASH_FOUND state=imported boot=9c1e... bytes=2289 path=/system/crash/9c1e...
```

The dump is erased only after it is imported, or when it is proven not to
be a dump: a header without the magic or failing its CRC, a size out of
range, or a payload failing its CRC. Everything else keeps it for the next
boot:

- a read error on the header or the payload;
- a refused import (storage fenced, full or failing), reported as
  `state=import-refused reason=... kept=yes`.

While a dump is held, the area reports `state=holding-dump`, and a new
fault does not overwrite it. The decision is a small pure function
(`src/crash_policy.h`); a host test checks every combination of facts. `crash` shows the
area's state. `crash test` deliberately executes an invalid instruction in
the kernel, to prove the path.

**Limits** (as of M101; [M102](nvme-irq-hpet-crash-m102.md) writes dumps
through a dedicated NVMe queue pair and adds a frame-ownership summary):

- The dump was written with the same NVMe queue the filesystem uses, so a
  fault inside the NVMe driver itself could leave no dump.
- There was no frame-ownership summary.
- A watchdog warning does not produce a dump.

## Checks

| Check | What it proves |
| --- | --- |
| `check_probe` (host) | MADT routing with overrides, and every refusal above. |
| `check_ioapic` (host) | Redirection entries from MPS flags, with reserved values refused. |
| `check_keyboard` (host) | Key events: make and break, extended keys, fake shifts and Pause skipped, modifiers, text (none for controls and escape sequences), names. |
| `check_settings` (host) | Declarations, three-level inheritance and overrides, defaults, parsing and ranges, the store round trip, and unknown and invalid lines. |
| `check_log` (host) | The sink sees each entry once, in order, as it is committed. |
| `check_efs_crash` (host) | Enabling is refused while either bank still owns blocks in the area, refused with other changes or outside the root scope, then allowed. Raw bytes in the area survive filling the volume and remounting. With pins, the area sits below them and the pin survives. Losing the feature is refused. |
| Q35 keys | Routing reported. QEMU's CPU use at an idle prompt is under half a CPU (0.01 measured). Keys typed through QMP wake the `HLT` and run a command. A Luau program receives Shift, A, B, Up and Enter as named down and up events with text and modifiers. A key pressed while a program computes reaches it through a ring-3 IRQ1 exit. A wait times out, and after the session the keyboard types into the editor again. |
| Q35 settings | A seeded store loads (an unknown key ignored and kept). A bad value and an unknown key are refused, and a change is fenced while a draft is pending. A change is published and logged with who made it. The host reads the store. The settings apply after reboot. `unset` returns the default. At `log.console=warn` an info line is logged but not shown, and at `debug` the command lines are shown. |
| Q35 crash dump 512 and 4096 | `crash test` faults in the kernel, and the dump (vector 6) is saved and then printed. The machine resets, and the next boot imports it to `/system/crash/BOOT` and re-arms. The host's copy holds the registers, stack pointer and log, including `command crash test`, and the inspector sees an empty area. |
| Q35 crash area | `crash enable` is refused while a file owns the area. On a free volume it is enabled in place, survives reboot, and the host agrees. |
| Q35 crash retained | On a full volume the import is refused: the dump is kept (the host inspector still finds it, valid), nothing is imported, and the area holds it. |
| `check_crash_policy` (host) | A dump is erased only after it is imported or proven corrupt, never on a read error or a refused import, over all 64 combinations. |
