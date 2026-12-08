# Eidolon on the original Setun, milestone 19

This is a native balanced-ternary boot seed for Setun-1958, not Setun-70.
It starts from a two-zone virtual FT-1 punched tape. Each zone has 54
nine-trit words; each word is represented by five punch rows. The program
uses the Setun's native 5-trit address, 3-trit opcode and 1-trit index
field. The assembler input is in `ports/setun/seed.setun`.

1. The emulator's operator **begin** operation reads the first zone into
   zone zero of ferrite memory and starts at `0000+`.
2. Eidolon's first guest instruction reads the second tape zone into the
   plus zone. The next two instructions copy it to drum zone 5 and back
   into the minus zone. A marker in the final word must match before
   the bootstrap jumps into that relocated code.
3. Stage two computes `12 + (-19)`, checks the negative branch, stores
   and reloads `-7`, and compares it with its expected value. The Setun's
   native output instruction prints `SETUN PASS` through the typewriter.
   The halt loads a positive status into R. Bad media or a bad test use
   the negative status and do not print success.

The tape includes a blank separator to work around one-record lookahead
in the C emulator's read loop. That row is not a guest word. The Python
emulator ignores it when decoding the next command zone. The tape starts
with the emulator's built-in initial-load logic, not a host memory
deposit. This tests the virtual tape format and emulated boot, not the
original paper reader's timing or a physical Setun.

## Run the exact tape

Build [Vladimir V.'s C emulator](https://github.com/askfind/Emulator-Setun-1958)
with `make`. From the archive's `images/setun` directory, start the built
`setun1958emu` executable (use its absolute path), then enter:

    prn 1
    begin

`prn 1` selects the Latin typewriter table. Expect `SETUN PASS`, then
`<STOP>` and register R displayed as 19683. That is the short-word value
+1 aligned to the high half of the 18-trit register (`3^9)); a failed boot
leaves -19683. Use a fresh emulator process for a cold boot. The archive
includes both the actual FT-1 file at `ptr1/paper.txt` and readable nonary
zone files. Do not use the emulator's `load` conversion command for this run:
it would replace the supplied FT-1 tape, including the separator.

## Rebuild and test

    make setun
    make check-setun SETUN_C_REPO=/path/to/Emulator-Setun-1958 SETUN_PY_REPO=/path/to/setun

Requires Python 3, Make, Git, a POSIX terminal for C console automation,
and the two pinned emulator checkouts:

- C: [askfind/Emulator-Setun-1958 at efbc1c5](https://github.com/askfind/Emulator-Setun-1958/tree/efbc1c56ba9c3cca116fb5bf0e2f82d12b5b5a51), built with `make`.
- Python: [Elara Novikova's Setun-1958 at d8887c9](https://github.com/elaranovikova/setun/tree/d8887c9a4cd1c64c509d5e37c73339d3ae9d0cf9),
  an explicit port of the C emulator, not an independent historical reference.

Both cores consume the same tape. The test compares the typewriter result,
halt address and R, and checks rejection for a missing second zone, a
bad last-word marker and a wrong arithmetic oracle. The Python test also
inspects the guest's stored -7 in minus FRAM and the execution trace.
Both builds are external dependencies and are not redistributed in this
archive. Background: [Brusentsov and Alvarez, Ternary Computers: The Setun and the Setun 70](https://opendl.ifip-tc6.org/db/conf/ifip9/sorucom2006/BrusentsovA06.pdf).
