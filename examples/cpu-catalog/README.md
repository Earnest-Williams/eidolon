# Q35 CPU catalog fixture

This example has the exact host-built baseline and AVX2 EFI files, their
recipes and manifests, and the baseline-ISA selector pinned to them.
The staged trial disk already contains both images and their paired states.
These are disposable QEMU-only fixtures, never installation media.

Use `make check-catalog` from the project root for an independent rebuild
and the validated QEMU boot sequence. For manual use, copy
`staged-trial.raw` before each experiment; use the copy as the modern VirtIO
disk at bus `pcie.0`, address `0x06`. Put `selector.efi` at
`EFI/BOOT/BOOTX64.EFI` on the disposable EFI boot volume, with the
versioned Q35 machine and matching x64 OVMF code and variables. Use a
serial log to observe the CPU and selector decisions.
