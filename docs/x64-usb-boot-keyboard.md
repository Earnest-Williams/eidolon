# x64 USB boot keyboard

The native x64 console can use one directly attached USB 2 HID boot keyboard
on Q35's `qemu-xhci` (PCI 1b36:000d). This is a separate input path from
PS/2 and COM1. It is not generic USB, composite HID, a hub or USB 3 driver.
It does not rescan or reattach if the bound keyboard is removed. Hardware
support has not been tested or inferred from the PCI identifiers.

The driver takes control after firmware exit, sizes BAR0 with address decoding
and bus mastering off, refuses addresses overlapping RAM, and resets the host.
The BAR may be above 4 GiB; the kernel uses its temporary supervisor-only MMIO
window with strict uncached memory. No user-accessible mapping is installed.
Short descriptor replies are accepted after successful control status. The
driver uses only the actual transferred bytes, and never accepts a truncated
required header or configuration. Only the bounded single-interface HID boot
keyboard configuration binds. The driver negotiates Boot Protocol, arms one interrupt-IN transfer at a time,
and verifies completion identity before reusing its report page. The class
driver gives the existing console decoder key transitions, not text or a new
input language. Layout changes affect both sources; modifier state belongs
to each physical keyboard. There is no software typematic or LED control.

The xHCI interrupt-IN endpoint is **polled**, not a CPU interrupt source.
The prompt and timed Luau key waits use bounded timer wake-ups while USB
polling is needed; PS/2 and serial routing remain intact. The driver keeps
128 interrupt-IN transfers queued, each with its own report slot in a
dedicated page. The controller completes one per key change, in order,
without the CPU, so keys typed while a program computes wait there instead
of overflowing the device's 16-event queue; the console takes them when the
program next waits, as many as its queues can hold. A slot is queued again
only after its own transfer completed. Broken transfers or disconnect stop
the controller and disable PCI bus mastering. The controller's coherent DMA
buffers are dedicated kernel-image pages, not pool leases or pages that can
be reused by an app or device after failure. If halt or bus-master disable
cannot be confirmed the controller stays quarantined and its pages stay
reserved until platform reset. There is no IOMMU claim.

Run `make check-guest-usb-keyboard` on the Q35 emulator. The guest test disables
the 8042, sends actual USB HID input with QMP, and observes typed commands,
UK layout, Luau key events, a line of about 70 key events typed while a
Luau loop runs, ring wrap and serial fallback after disconnect.
It also checks an unsupported HID mouse does not bind. A host test covers
malformed/truncated descriptors, modifiers, duplicate usages, and rollover.
