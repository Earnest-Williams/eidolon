"""Assemble a small original Setun-1958 seed into nonary zones and FT-1 tape."""
import argparse
from pathlib import Path

OPS = {"LOAD":"+00", "ADD":"+0+", "SUB":"+0-", "STORE":"-++",
       "JN":"0+-", "JZ":"0+0", "STOP":"+--", "READ1":"-00",
       "TTY":"-00", "DRUMW":"-0+", "DRUMR":"-0-"}
NONARY = dict(zip(("--","-0","-+","0-","00","0+","+-","+0","++"), "WXYZ01234"))
PUNCH = dict(zip(NONARY, ("_O_.O_", "_O_.__", "_O_._O", "___.O_", "_OO.OO",
                          "___._O", "__O.O_", "__O.__", "__O._O")))
TTY = {"S":3, "E":10, "T":4, "U":5, "N":-1, "P":0, "A":6}


def tern(n, width):
    digits = ""
    for _ in range(width):
        n, rem = divmod(n + 1, 3)
        digits = "-0+"[rem] + digits
    if n:
        raise ValueError("balanced ternary value out of range")
    return digits


def address(zone, index):
    if not 0 <= index < 54 or zone not in (0, -1):
        raise ValueError("illegal zone or word index")
    return tern(zone, 1) + tern(index//2 - 13, 3) + str(index % 2).replace("1", "+")


def message(s):
    codes = []
    for ch in s:
        if ch == " ":
            codes += [11, 10, 12]  # digits, space, letters
        else:
            codes.append(TTY[ch])
    while len(codes) % 3 != 2:
        codes.append(12)  # harmless letters shift
    codes.append(-13)    # end-of-message must be the third trit group
    trits = "".join(tern(n, 3) for n in codes)
    return [trits[i:i+9] for i in range(0, len(trits), 9)]


def assemble(source, variant="stock"):
    zones, names, patches = {}, {}, []
    zone = None
    for text in source.splitlines():
        label, sep, line = text.split(";", 1)[0].strip().partition(":")
        if not sep:
            line = label
        else:
            if zone is None or label in names:
                raise ValueError("invalid label")
            names[label] = (zone, pos)
        if not line.strip():
            continue
        op, _, arg = line.strip().partition(" ")
        if op == ".zone":
            zone = {"0":0, "-":-1}[arg]
            if zone in zones:
                raise ValueError("duplicate zone")
            zones[zone] = ["000000000"] * 54
            pos = 0
            continue
        if op == ".at":
            new = int(arg)
            if not pos <= new < 54:
                raise ValueError("invalid placement")
            pos = new
            continue
        if op == ".word":
            n = int(arg)
            if sep and ((label == "wanted" and variant == "oracle") or
                        (label == "stamp" and variant == "marker")):
                n += 1
            vals = [tern(n, 9)]
        elif op == ".tty":
            vals = message(arg)
        elif op in OPS:
            patches.append((zone, pos, op, arg))
            vals = ["000000000"]
        else:
            raise ValueError(f"unknown op {op}")
        if zone is None or pos + len(vals) > 54:
            raise ValueError("zone overflow")
        zones[zone][pos:pos+len(vals)] = vals
        pos += len(vals)
    for z, pos, op, arg in patches:
        addr = address(*names[arg]) if arg in names else arg
        if len(addr) != 5 or not set(addr) <= set("-0+"):
            raise ValueError("expected a five-trit address")
        zones[z][pos] = addr + OPS[op] + "0"
    if list(zones) != [0, -1]:
        raise ValueError("requires one bootstrap and one relocatable tape zone")
    return list(zones.values())[:1 if variant == "short" else 2]


def build(src, output, variant):
    zones = assemble(src, variant)
    output.mkdir(parents=True, exist_ok=True)
    (output / "ptr1").mkdir(exist_ok=True)
    for sub in ("ptr2", "ptp1", "tty1", "drum", "script"):
        (output / sub).mkdir(exist_ok=True)
    for dummy in ("ptr2/paper.txt", "ptp1/.keep", "tty1/.keep", "drum/.keep", "script/script.sst"):
        (output / dummy).write_text("", encoding="ascii")
    tape, filenames = [], []
    for i, zone in enumerate(zones):
        if i:
            # C reader consumes a lookahead row when zone count becomes zero.
            # The Python reader does not, but skips this non-data row.
            tape.append("___.__")
        name = f"stage{i}.txs"
        filenames.append(name)
        records = []
        for word in zone:
            p = "0" + word
            pairs = [p[j:j+2] for j in range(0, 10, 2)]
            tape.extend(PUNCH[v] for v in pairs)
            records.append("".join(NONARY[v] for v in pairs))
        (output / name).write_text("\n".join(records) + "\n", encoding="ascii")
    (output / "eidolon.lst").write_text("\n".join(filenames) + "\n", encoding="ascii")
    (output / "ptr1/paper.txt").write_text("\n".join(tape) + "\n", encoding="ascii")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--variant", default="stock", choices=("stock", "oracle", "marker", "short"))
    a = ap.parse_args()
    build(a.src.read_text(), a.out, a.variant)
