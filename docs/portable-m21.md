# Eidolon: hardware knowledge and the first portable program

The earlier ports are now records in `knowledge/ports.json`, not a table that
guesses every model of CPU. Each record says how the machine was brought up,
whether the memory unit is an octet, a ternary trit or a 48-bit word, which
build recipe exists, and what the test actually proved. Emulator, RTL,
and generic-surrogate evidence are distinct. The recorded proof never
implies a physical board test.

Run `python3 knowledge/catalog.py` to list all 13 targets. Run
`python3 knowledge/catalog.py --plan build/demo.eidb` to match a capsule's
requirements against the recorded service contract and print candidate build
targets. This planner is read-only. It does not infer hardware capabilities
from a model name, discover unknown devices, or automatically launch a build.

## One program, two native backends

`portable/demo.eid` builds once into the 19-byte `demo.eidb`. Both guest
executables embed those exact bytes. A common freestanding interpreter
implements a bounded stack, unsigned 16-bit wraparound arithmetic, and one
explicit console capability. The sample computes `((65535 + 3) mod 65536)
× 357 = 714`, then emits `02ca`. The verifier checks the entire program
before doing I/O, including opcode layout, stack bounds, declared effects,
and the terminal instruction. There is no guest path to raw hardware I/O.

The x86-64 build reaches the interpreter after exiting UEFI Boot Services and
uses the COM1 adapter and software multiplier. The FE310 build enters from
QEMU's SiFive E reset path and uses its UART adapter. It selects a native
multiply routine only if live `misa` advertises M, otherwise the baseline
shift-and-add routine. The same FE310 ELF passed both CPU configurations,
and its capsule bytes did not change.

    make portable
    make check-portable QEMU_FE310=/path/to/qemu-system-riscv32

The x86 check also needs QEMU x86-64 and matched OVMF code and vars files
(`QEMU`, `OVMF_CODE`, `OVMF_VARS`). Override `OUT`, `CLANG`, `PE_LINK`,
and `RV32_LD` as for the earlier targets. See the evidence directory for log
excerpts. The ZIP contains the exact demonstration capsule and both guest
executables under `images/portable`. The two guest executables currently
embed the capsule at build time, rather than loading standalone applications.

## What is not portable yet

This is a first executable contract, not a shared full OS or JIT. A next
step is to separate portable application intent from this byte encoding,
then allow a native lowering to target other representations. For example,
Setun can use its own signed arithmetic and typewriter and the B5500 its
stack and I/O descriptors. Their records are included now; neither claims
to run the octet capsule. A port that boots but has no runtime backend is
listed separately from a verified capsule target.
