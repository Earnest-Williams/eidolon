"""Compile the portable demonstration source to an architecture-neutral capsule."""
from pathlib import Path
import sys


def compile_program(source):
    code = bytearray()
    caps = 0
    for raw in source.splitlines():
        fields = raw.split(";", 1)[0].split()
        if not fields:
            continue
        op = fields[0]
        if op == "push" and len(fields) == 2:
            code.extend(b"\x01" + int(fields[1], 0).to_bytes(2, "little"))
        elif len(fields) == 1:
            code.append({"add":2, "mul":3, "print":4, "end":255}[op])
            caps |= int(op == "print")
        else:
            raise ValueError(f"unsupported operation: {raw}")
    if not 0 < len(code) <= 64:
        raise ValueError("invalid code length")
    return b"EID\x01" + bytes((caps, len(code))) + code


if __name__ == "__main__":
    src, binary, header = map(Path, sys.argv[1:])
    data = compile_program(src.read_text())
    binary.write_bytes(data)
    header.write_text("static const uint8_t capsule[] = {" + ",".join(map(str, data)) + "};\n")
