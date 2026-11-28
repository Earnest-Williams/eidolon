# Watchdog-backed trial boot

The Q35 fixture can require an Intel 6300ESB-compatible watchdog on a trial.
The stable selector consumes the attempt durably, loads and checks the
candidate, arms the watchdog and transfers control. If the device is absent
or cannot be armed, the selector runs the confirmed pair instead. It does
not launch an unprotected trial. Keeping the consume record on that path is
conservative: a later boot cannot retry the same candidate automatically.

The reference code expects PCI 00:07.0, verifies the device ID and the
firmware-assigned memory BAR, and uses two approximately 1.5-second stages
without requesting an interrupt between them. It does not lock the timer
permanently. The candidate disarms only after it validates the selected
state, writes a matching health record and receives a successful flush.

The test harness uses a read-only-in-practice QEMU Machine Protocol
connection over pipes: it negotiates capabilities but sends no reset,
stop or resume command. In the hang case the candidate halts immediately
after firmware handoff, before PCI/block setup. QEMU reports
`WATCHDOG action=reset` followed by `RESET`; the same running emulator
process then boots the confirmed image and rereads the original data from
the same persistent disk, without host edits between failure and fallback.
The harness also verifies:

- A healthy trial flushes health before disarming, outlives the previous
  deadline, and is promoted on the next boot.
- A requested watchdog with no device present never starts the candidate.
- A write failure on the health sector leaves the watchdog armed; the
  watchdog resets the VM and the previous pair returns.

A failed *flush* could leave complete unacknowledged health visible after
reset. The kernel would not disarm on an error, but this does not prove
that reboot could not recover a complete record. The watchdog tests inject
a write failure with confirmed unchanged bytes instead.

This is a QEMU reference milestone only: it does not prove physical
watchdog behavior, power-loss recovery, forced reset by a malicious kernel,
or health of a full userspace. The normal discovery-only EFI does not
include this watchdog. The code is an original small register-level
implementation based on the hardware interface, not a copy of the QEMU
model or a Linux driver.

References: [Intel 6300ESB datasheet, chapter 16](https://www.intel.cn/content/dam/doc/datasheet/6300esb-io-controller-hub-datasheet.pdf),
[QEMU watchdog model](https://github.com/qemu/qemu/blob/master/hw/watchdog/wdt_i6300esb.c)
and [QMP events](https://www.qemu.org/docs/master/interop/qemu-qmp-ref.html#event-watchdog).
