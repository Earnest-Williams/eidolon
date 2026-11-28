# Eidolon RISC-V: from bit-serial RV32I to RV64 supervisor mode

The two new seeds exercise different ends of the hardware range. They both
run the project's existing freestanding SHA-256 source, not a host-language
replacement of that code.

- [SERV](serv.md) uses upstream bit-serial RTL. The test surrounds the core with
  loadable memory and a console/exit interface. These are simulation harness
  components, not capabilities built into SERV. The software targets plain
  RV32I.
- [JH7110 / VisionFive 2](jh7110.md) is a supervisor payload for the board's
  standard OpenSBI and U-Boot chain, not replacement SPI firmware. Generic
  RV64 boot testing verifies a shared firmware contract; it does not
  simulate the physical StarFive board.

Use `make riscv` to build both plus the previous ESP32-C3 and FE310 seeds,
or follow each linked guide to run only one. None of these seeds includes
the full Eidolon kernel, filesystem, agent or JIT.
