# M102: NVMe and HPET interrupts, crash dumps that survive the disk driver, frame owners

[Project status](../../PROJECT-STATUS.md) · [M101](interrupts-settings-crash-m101.md) · [Future systems plan, F1 and section 13](../future-systems-plan.md)

M102 closes the three limits M101 left:

- disk I/O was still polled, and the HPET and MSI-X were not used;
- a fault inside the disk driver could leave no dump;
- dumps had no summary of who owns which memory.

Everything here is in the native images. The bootfs trial kernels build
the NVMe driver without any of it.

## NVMe completions by MSI-X (F1)

At start-up the driver walks the NVMe function's PCI capability list for
MSI-X. When it finds it, the driver:

1. programs table entry 0 to deliver vector 67 to the boot CPU's local
   APIC (fixed delivery, edge);
2. enables MSI-X;
3. stops writing the interrupt mask register, which is undefined under
   MSI-X;
4. creates the filesystem's I/O completion queue with interrupts enabled.

The admin queue uses the same entry.

**Waiting.** With interrupts on, a filesystem command that has not
completed waits in `nvme_idle`, which the kernel supplies. That sleeps in
`HLT` until any interrupt, or until a 30 ms timer (see HPET below). The
completion queue's phase bit stays the only evidence that a command
finished. The wake is just a hint to look again. A command that takes more
than 1,000 waits is treated as lost ownership, like the polled path's
timeout.

An NVMe interrupt that arrives while a ring-3 program runs is acknowledged
and the program resumed. One that arrives in the kernel only wakes the
`HLT`.

**Setting.** `storage.interrupts` (on by default) switches between
interrupt and polled waiting. Off means the controller sends nothing: the
MSI-X entry stays masked from start-up until interrupts are turned on, and
is masked again when they are turned off. Merely not sleeping is not
enough. Polling is also used when the function has no
MSI-X, and during boot, before the IDT and the routes exist. `storage`
reports:

- the mode;
- how many commands completed after an interrupt wait and how many
  completed while still being polled;
- the waits and the MSI-X wakes;
- whether the crash queue exists.

**Parity.** The Q35 test runs the same six writes and commits twice on
fresh volumes, once with interrupts and once polled, on both sector sizes.
The interrupt run sleeps 58 times, and each sleep is woken by MSI-X. The
polled run never waits and receives no NVMe interrupt at all; before the
mask, it received 11. Both end at the same generation, and the host reads
byte-identical files from both.

## HPET (F1)

Console seeds record the HPET table's timer block address (system memory
space, 1 KiB aligned, else nothing). The kernel then:

1. validates the capabilities: a tick of 1 to 100 ns, at least one timer,
   and a nonzero revision. It also checks that the counter moves within
   about 1 ms, and keeps moving through the 20 ms TSC cross-check, bounded
   by 200 ms of TSC time. A stalled counter is reported
   (`timer0=unused counter=stalled`) and never routed, so boot cannot hang
   on it;
2. starts the main counter, with legacy routing off;
3. routes timer 0 through the I/O APIC on vector 68 only when the timer
   advertises an unclaimed input served by that I/O APIC. It excludes
   Q35 PCI INTx GSIs 16–23 and the active legacy inputs. On a stock Q35
   whose HPET advertises only those inputs plus the cascade and RTC, the
   counter still works but timer 0 is reported as `unrouted`.

`tsc_ppm` cross-checks the PIT-calibrated TSC over 20 ms of HPET time.
Under TCG this is timing noise, not a hardware measurement.

Timed waits use HPET timer 0 where safely routed; otherwise they use a
local APIC one-shot. On the tested QEMU Q35 profiles, including
`pc-q35-7.2`, the native serial report showed `timer0=unrouted` and an
interrupt trace confirmed that a `keyboard.next` timeout used the local
APIC timer. The same timer selection covers NVMe interrupt waits. In either case, a tick that expires as the timer is
stopped is taken in kernel mode, so it cannot end a program's next slice.

## Crash dumps that survive the disk driver

**Problem.** In M101 the dump went through the filesystem's own NVMe queue.
A fault in the middle of an NVMe command left that queue with a command in
flight, so the dump's write could never complete.

**A dedicated queue pair.** The driver now asks for two I/O queue pairs.
Pair 2 is created polled, and nothing but the crash path uses it. Its
queues, its private admin queue and its bounce page live in the kernel
image, not in pool frames, so nothing the driver did before the fault can
have released or reused them. The crash device writes the volume's blocks
through pair 2 (`path=nvme-queue2` in the area report).

**Reset as the last resort.** If pair 2 does not complete a command, for
example because the controller is not ready, the crash path:

1. disables the controller;
2. brings it back on its private admin queue;
3. recreates pair 2 alone;
4. retries.

The filesystem's queues are abandoned, and the machine resets after the
dump anyway. The save line reports `controller_resets=N`.

Only the fatal path may reset the controller. `gu_crash` enables it
(`nvme_crash_fatal`) just before writing. Everywhere else, a failed crash
command just fails. The boot-time import and clear use the filesystem's
own device, so clearing an imported dump can never strand ordinary I/O.

**Tests.** `crash test nvme` faults inside the driver after ringing a
filesystem flush's doorbell. `crash test nvme-reset` also disables the
controller first. Both refuse a read-only or non-NVMe volume before arming. On both sector sizes, the dump is saved (with 0 and 1
resets respectively), imported on the next boot, and read back by the host.

## Frame owners

`fp_summarize` walks the frame pool's run table read-only and bounded,
and reports:

- totals by state (free, owned, quarantined, dirty), with DMA grants and
  loans;
- each owner's frames in each state, largest holders first.

The frame seed checks that the table uses its fixed descriptor storage,
and the summary checks that its runs tile the frames exactly. It reports
the largest 16 owners even if smaller owners precede them in the table.

The console command `memory` prints the summary. On a fatal fault it is
optional serial output only, after the durable dump has been saved:

```text
frames total=6433 runs=8 free=6422 owned=11 quarantined=0 dirty=0 dma=5 loaned=0 owners=2
owner 8000000000000003 broker owned=6 quarantined=0 dirty=0 dma=0 loaned=0
owner fffffffffffffffe nvme owned=5 quarantined=0 dirty=0 dma=5 loaned=0
```

## Checks

| Check | What it proves |
| --- | --- |
| `check_hpet` (host) | Route choice within the active I/O APIC and excluding claimed inputs, or none and tick arithmetic without overflow. |
| `check_probe` (host) | The HPET base is taken only from a memory-space, aligned table. |
| `check_frame_pool` (host) | The summary groups by owner and state, orders by size, counts the owners past the table, and refuses an inconsistent run table. |
| Q35 storage interrupts 512 and 4096 | An interrupt run and a polled run of the same workload. The interrupt run waits and is woken by MSI-X, the polled one never waits, and both reach the same generation with identical file bytes. |
| Q35 crash nvme 512 and 4096 | A fault inside the NVMe driver, with a command in flight, saves a dump through pair 2 without a reset. The dump is imported with the log; the frame summary follows on serial after the save. |
| Q35 crash nvme-reset 512 and 4096 | The same with the controller disabled: one controller reset, then the dump is saved and imported. |

**Limits:**
- MCFG and PCIe extended configuration space are still unused.
- Only one MSI-X vector exists, shared by the admin queue and queue 1.
- A wedged controller that a disable and enable cannot recover still loses
  the dump.
- The frame summary covers the frame pool only, not the kernel image or
  firmware-owned memory.
