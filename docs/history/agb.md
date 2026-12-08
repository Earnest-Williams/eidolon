# Eidolon on Nintendo AGB, milestone 14

Target: the original Game Boy Advance's 16.777216 MHz ARM7TDMI (ARMv4T).
This is a freestanding bare-metal cartridge seed, not an OS with a shell.
It runs from Game Pak ROM, sets up an internal WRAM stack, and drives the
240x160 LCD directly in Mode 3. A cartridge header branch enters in ARM state;
a small test crosses into Thumb and back. It verifies IWRAM BSS, tests two
distinct words across the 256 KiB EWRAM mapping and restores them, and uses the
same SHA-256 implementation as the x86 trial selector and the other ARM ports.

## Run it

Open `eidolon-agb.gba` from the archive in mGBA. On the status screen, press the
emulator control mapped to the GBA **A** button. The footer should change to
`A BUTTON RECEIVED`. If you'd like to try real hardware, use a compatible GBA
flash cartridge and its normal ROM loading procedure; the ROM has no save
driver and does not write flash. No physical GBA or official BIOS was tested.

## Build and check

Requires Clang, LLD, Make and Python 3; the integration test uses an installed
mGBA libretro shared library, such as Debian's `libretro-mgba` package.

    make agb
    make check-agb MGBA_CORE=/path/to/mgba_libretro.so

Use `OUT` to change the output directory and `CLANG` / `ARM_LD` to select
tools. The default ROM is `build/agb/eidolon-agb.gba`. No GBA SDK or BIOS is
linked or required to build it. The packer fills the required cartridge
signature/logo field and computes the header complement; the logo field is
the standard compatibility data from devkitPro's gbafix, not code.

The test loads the packaged ROM into mGBA 0.10.5 with its built-in firmware
substitute. It independently validates the cartridge boot branch, logo
digest and header complement (and rejects malformed fixtures), then captures
the actual 240x160 emulator framebuffer. It checks all three success panels,
that a held-at-boot A does not count as a new press, and that a fresh A press
changes only the LCD footer. With a modified hash oracle the cartridge
reports failure and ignores the keypad. See `evidence/m14-agb` for the
captured frames. This verifies emulated CPU, display, and keypad behavior,
not real BIOS logo validation or bus timing.

References: [GBA hardware and cartridge format (GBATEK)](https://mgba-emu.github.io/gbatek/),
[devkitPro gbafix](https://github.com/devkitPro/gba-tools/blob/master/src/gbafix.c),
and [mGBA](https://github.com/mgba-emu/mgba).
