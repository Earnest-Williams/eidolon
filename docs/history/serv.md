# SERV: bit-serial RV32I

This is a bare-metal seed for the upstream [SERV core](https://github.com/olofk/serv/tree/7d9cde4e6ca4f4c84d7512a752a4c187537dd373).
It runs on the unmodified one-bit SERV RTL with `W=1`, CSR, MDU and compressed
instructions off, and no operating system. It does not require a privileged
register, a wait-for-interrupt instruction, or any extension to RV32I.

The companion simulation board preloads 8 KiB of shared instruction/data SRAM.
The CPU begins fetching at address zero after reset. The seed sets its stack,
clears deliberately non-zero BSS, checks four byte lanes through the CPU data
bus, and computes and compares SHA-256 against the expected digest for `abc`.
It uses the same Eidolon SHA-256 C implementation as the other ports, not a
simulator or host hash service. Console output is a memory-mapped host sink, not
a physical UART.

## Build and run the RTL test

Use GNU Make 4.3 or newer, Python 3, Clang and LLD. To run the test, install
Icarus Verilog with `iverilog` and `vvp` available, and obtain upstream SERV
1.4.0, commit `7d9cde4e6ca4f4c84d7512a752a4c187537dd373`:

```sh
make serv
git clone --branch 1.4.0 --depth 1 https://github.com/olofk/serv.git /path/to/serv
make check-serv SERV_RTL=/path/to/serv
```

The compiler and linker can be overridden with `CLANG` and `RV32_LD`; the
default output directory is `build/serv`. `eidolon-serv.hex` is a 2048-line
word preload for the supplied bench, and `eidolon.elf` is its corresponding
executable. Upstream ISC-licensed RTL is not included in the release; the test
checks the Git revision and that its tracked RTL is unmodified.

Expected test behavior:

- Two boots reach `eidolon: SERV boot OK` from reset PC zero, with SRAM retained
  between them. The second reset must clear the dirty BSS left by the first
  run.
- The modeled fetch port rejects compressed, SYSTEM (including CSR), and
  M-extension instruction encodings during execution.
- A separate SRAM preload with a changed expected digest reaches the real
  failure path but never reports boot success.
- The trace reports clocks in this RTL configuration. The SHA interval
  includes the digest comparison and small marker overhead. The harness
  acknowledges memory transactions without additional wait states; these
  are simulated clock counts, not an FPGA or silicon timing measurement.

The memory, host console and test markers are a minimal simulation board, not
a configured ASIC or FPGA board. No synthesis, physical boot, flash, UART pin
timing, or full Eidolon kernel was tested.
