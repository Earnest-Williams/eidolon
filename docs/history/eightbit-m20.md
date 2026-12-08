# Eidolon on the Intel 8008 and Zilog Z80

These are separate native seeds for two different 8-bit architectures.
See the [Intel 8008](i8008.md) and [Zilog Z80](z80.md) instructions for their
different entry points, emulators, and test evidence. The CPU name alone
does not specify a boot device, memory wiring, or console, which are
supplied by each port's machine configuration.

The 8008 uses the SCELBI simulator's documented RAM load and runs from reset
address zero. The Z80 instead comes up on a native RC2014 ROM at reset,
without first invoking a monitor. Neither procedure needs third-party guest
software.

    make eightbit
    make check-eightbit

The aggregate check requires both sets of external emulator dependencies
listed in the target guides. These are boot/self-test seeds, not ports of
Eidolon's full kernel. No physical hardware was tested.

From the archive, the quick launch paths are:

- In `images/i8008`, run `scelbi boot.ini`.
- In `images/z80`, run `rc2014 -m z80 -8 -r eidolon-rc2014.rom`.
