"""Assemble the small, explicit subset of Intel 8008 required by Eidolon's seed."""
from ast import literal_eval
from pathlib import Path
import argparse
import re

FIXED = {"HLT": 0x00, "RRC": 0x0a, "RET": 0x07, "RTZ": 0x2b, "DCD": 0x19,
         "ICH": 0x28, "INL": 0x30}
IMMED = {"ADI": 0x04, "LAI": 0x06, "LDI": 0x1e, "XRI": 0x2c, "LHI": 0x2e,
         "LLI": 0x36, "CPI": 0x3c}
BRANCH = {"JFC": 0x40, "JMP": 0x44, "CAL": 0x46, "JFZ": 0x48,
          "JFS": 0x50, "JTC": 0x60, "JTP": 0x78}
REGS = "ABCDEHLM"


def number(token, labels, pass_one, bits):
    if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", token):
        if pass_one:
            return 0
        try:
            n = labels[token]
        except KeyError as exc:
            raise ValueError(f"unknown label {token}") from exc
    else:
        n = int(token, 0)
    if not 0 <= n < 1 << bits:
        raise ValueError(f"value outside {bits}-bit range: {token}")
    return n


def instruction(op, arg, labels, first):
    if op in FIXED and not arg:
        return bytes([FIXED[op]])
    if re.fullmatch(r"L[ABCDEHLM][ABCDEHLM]", op) and op != "LMM" and not arg:
        return bytes([0xc0 + (REGS.index(op[1]) << 3) + REGS.index(op[2])])
    if op in IMMED:
        return bytes([IMMED[op], number(arg, labels, first, 8)])
    if op == "LHLI":
        addr = number(arg, labels, first, 14)
        return bytes([IMMED["LHI"], addr >> 8, IMMED["LLI"], addr & 0xff])
    if op in BRANCH:
        addr = number(arg, labels, first, 14)
        return bytes([BRANCH[op], addr & 0xff, addr >> 8])
    if op == "OUT":
        port = number(arg, labels, first, 5)
        if port < 8:
            raise ValueError("use absolute 8008 output indexes 8 through 31")
        return bytes([0x41 | (port << 1)])
    if op == ".ASCIZ":
        return literal_eval(arg).encode("ascii") + b"\0"
    raise ValueError(f"unsupported instruction or arguments: {op} {arg}")


def assemble(source):
    # Comments appear on separate lines or after these instructions. Do not
    # split semicolons in string literals, which themselves are a directive.
    tokens = []
    for idx, src in enumerate(source.splitlines(), 1):
        s = src.strip()
        if not s or s.startswith(";"):
            continue
        if not s.upper().startswith(".ASCIZ "):
            s = s.split(";", 1)[0].strip()
        tokens.append((idx, s))
    if not tokens or not tokens[0][1].upper().startswith(".ORG "):
        raise ValueError(".org origin is required at start")
    origin = number(tokens[0][1].split(None, 1)[1], {}, False, 14)
    labels = {}
    result = b""
    for first in (True, False):
        pc = origin
        out = bytearray()
        for idx, s in tokens[1:]:
            try:
                if s.endswith(":"):
                    label = s[:-1]
                    if first:
                        if label in labels or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", label):
                            raise ValueError(f"invalid or duplicate label {label}")
                        labels[label] = pc
                    continue
                fields = s.split(None, 1)
                code = instruction(fields[0].upper(), fields[1] if len(fields) > 1 else "", labels, first)
                pc += len(code)
                if pc > 0x4000:
                    raise ValueError("image exceeds 14-bit address space")
                out += code
            except (TypeError, ValueError, SyntaxError, AttributeError) as exc:
                raise ValueError(f"line {idx}: {exc}") from exc
        result = bytes(out)
    if not result:
        raise ValueError("empty program")
    return origin, result


def intel_hex(origin, raw):
    def rec(addr, typ, data):
        payload = bytes([len(data), addr >> 8, addr & 0xff, typ]) + data
        return ":" + (payload + bytes([-sum(payload) & 255])).hex().upper()
    return "\n".join([rec(origin + i, 0, raw[i:i + 16]) for i in range(0, len(raw), 16)]
                     + [rec(0, 1, b"")]) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("bin", type=Path)
    parser.add_argument("hex", type=Path)
    args = parser.parse_args()
    origin, raw = assemble(args.source.read_text())
    if origin != 0 or len(raw) >= 0x0200 or raw[0] != BRANCH["JMP"]:
        raise ValueError("expected SCELBI reset image below scratch RAM, beginning with JMP")
    args.bin.write_bytes(raw)
    args.hex.write_text(intel_hex(origin, raw))


if __name__ == "__main__":
    main()
