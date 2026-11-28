"""Tiny assembler for two native B5500 CARD LOAD SELECT records."""
from pathlib import Path
import sys

# retro-B5500's ANSI substitutes for the 64 BIC values. Eight per word.
BIC = '0123456789#@?:>}+ABCDEFGHI.[&(<~|JKLMNOPQR$*-);{ /STUVWXYZ,%!=]"'
OP = {k: int(v, 8) for k, v in {
    "ITI":"0211", "ADD":"0101", "SUB":"0301", "MUL":"0401", "IIO":"4411", "ZP1":"2411",
    "STD":"0421", "SND":"1021", "EQL":"4425", "SSF":"2141",
    "FWD":"4231", "BACK":"4131", "FALSENEXT":"0231", "FALSEBACK":"0131",
}.items()}
BRANCH = {"FWD", "BACK", "FALSENEXT", "FALSEBACK"}


def assemble(text):
    if len(BIC) != 64 or len(set(BIC)) != 64:
        raise ValueError("BIC table must be bijective")
    ranges, syms, items = [], {}, []
    pc = -1
    for raw in text.splitlines():
        line = raw.partition("#")[0].strip()
        if not line:
            continue
        if line.endswith(":"):
            label = line[:-1]
            if label in syms or pc < 0:
                raise ValueError("invalid label")
            syms[label] = pc
            continue
        op, _, arg = line.partition(" ")
        if op == ".card":
            pc = int(arg) * 4
            ranges.append((pc, pc + 80))
            continue
        lo, hi = ranges[-1]
        if op == ".at":
            dest = int(arg) * 4
            if not lo <= pc <= dest <= hi:
                raise ValueError("invalid padding")
            pc = dest
            continue
        if op.startswith(".") and pc % 4:
            raise ValueError("data must begin on a word boundary")
        if op == ".message":
            width = ((len(arg) + 1 + 7) // 8) * 4
        elif op.startswith("."):
            width = 4
        else:
            width = 2 if op in BRANCH else 1
        if not lo <= pc < pc + width <= hi:
            raise ValueError("record overflow")
        items.append((pc, op, arg, width))
        pc += width

    if ranges != [(64, 144), (256, 336)]:
        raise ValueError("invalid cards or addresses")
    out = {}
    for pc, op, arg, width in items:
        if op in BRANCH:
            back = op in ("BACK", "FALSEBACK")
            delta = (syms[arg] - (pc + 2)) * (-1 if back else 1)
            if not 0 < delta <= 1023:
                raise ValueError("invalid branch distance")
            vals = [delta * 4, OP[op]]
        elif op in ("LIT", "OPD"):
            n = int(arg)
            if not 0 <= n < 1024:
                raise ValueError("literal or PRT offset too large")
            vals = [n * 4 + (2 if op == "OPD" else 0)]
        elif op in OP and not arg:
            vals = [OP[op]]
        elif op == ".message":
            codes = [BIC.index(c) for c in arg] + [31]  # group mark terminates SPO output
            codes += [0] * (width * 2 - len(codes))
            vals = [a * 64 + b for a, b in zip(codes[::2], codes[1::2])]
        elif op in {".word", ".readcard", ".spo"}:
            n = int(arg)
            if op == ".readcard": n += (10 << 40) | (1 << 26) | (1 << 23)
            if op == ".spo": n += 30 << 40
            if not 0 <= n < 1 << 48:
                raise ValueError("data exceeds machine word")
            vals = [(n >> shift) & 4095 for shift in (36, 24, 12, 0)]
        else:
            raise ValueError(f"unknown operation {op}")
        if len(vals) != width:
            raise ValueError("assembler width mismatch")
        for i, val in enumerate(vals):
            if pc + i in out:
                raise ValueError("overlapping data")
            out[pc + i] = val
    return "\n".join("".join(BIC[v >> 6] + BIC[v & 63] for v in
                             (out.get(i, 0) for i in range(lo, hi))) for lo, hi in ranges) + "\n"


if __name__ == "__main__":
    Path(sys.argv[2]).write_text(assemble(Path(sys.argv[1]).read_text()), encoding="ascii")
