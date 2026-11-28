"""Execute the packaged Intel 8008 binary on unmodified SIMH SCELBI."""
import argparse
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

BANNER = "EIDOLON / INTEL 8008"
OK = "EIDOLON 8008 BOOT OK"
FAIL = "EIDOLON 8008 RAM FAIL"
PASS_LINES = ("16K RAM HIGH/LOW PASS", "ALU FLAGS PASS", "NESTED CALL/RET PASS")


def read_ihex(lines):
    out = bytearray()
    end = False
    for line in lines.splitlines():
        if not line.startswith(":") or end:
            raise ValueError("invalid Intel HEX line")
        rec = bytes.fromhex(line[1:])
        if len(rec) < 5 or rec[0] != len(rec) - 5 or sum(rec) & 0xff:
            raise ValueError("Intel HEX length/checksum error")
        addr, kind = int.from_bytes(rec[1:3], "big"), rec[3]
        if kind == 1 and addr == rec[0] == 0:
            end = True
        elif kind == 0 and addr == len(out):
            out.extend(rec[4:-1])
        else:
            raise ValueError("unexpected Intel HEX loader format")
    if not end:
        raise ValueError("Intel HEX missing end record")
    return bytes(out)


def boot(simh, raw, scratch_fault_at=None):
    with TemporaryDirectory(prefix="eidolon-i8008-") as tmp:
        d = Path(tmp)
        (d / "seed.bin").write_bytes(raw)
        commands = ["reset all", "set i8008 16K", "set i8008 itrap", "load seed.bin",
                    "deposit -a 1000 Q", "deposit -a 37000 9"]
        if scratch_fault_at is not None:
            bp = f"{scratch_fault_at:o}"
            commands += [f"break {bp}", "go", "deposit -a 37000 !", f"nobreak {bp}", "continue"]
        else:
            commands += ["go"]
        commands += ["examine sp", "examine -a 1000", "examine -a 37000", "exit"]
        (d / "boot.ini").write_text("\n".join(commands) + "\n")
        p = subprocess.run([simh, "boot.ini"], cwd=d, stdin=subprocess.DEVNULL, check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=10)
        return p.stdout


def check_log(log, size, failure):
    lines = log.splitlines()
    if not ("SCELBI simulator" in log and f"{size} Bytes loaded." in lines and
            "HALT instruction" in log and re.search(r"^SP:\s+0+$", log, re.M) and
            re.search(r"^1000:\s+Q$", log, re.M) and re.search(r"^37000:\s+9$", log, re.M)):
        raise ValueError(f"loader, halt, stack or scratch restore verification failed:\n{log}")
    got = [line for line in lines if line in {BANNER, OK, FAIL, *PASS_LINES}]
    expect = [BANNER, FAIL] if failure else [BANNER, *PASS_LINES, OK]
    if got != expect or ("Breakpoint, PC:" in log) != failure:
        raise ValueError(f"incorrect boot outcome:\n{log}")


def main(simh, directory):
    # A user-supplied relative executable path is resolved before changing CWD.
    if "/" in simh:
        simh = str(Path(simh).resolve())
    raw = (directory / "eidolon-i8008.bin").read_bytes()
    if raw != read_ihex((directory / "eidolon-i8008.hex").read_text()):
        raise ValueError("Intel HEX scratch-loader image does not match packaged binary")
    # Locate the high-RAM read by its native instruction sequence:
    # LAI A5, LMA, [LAM], CPI A5. Corrupt that RAM byte after LMA runs.
    needle = bytes.fromhex("06 a5 f8 c7 3c a5")
    if raw.count(needle) != 1:
        raise ValueError("missing unique high-RAM verification location")
    bp = raw.index(needle) + 3
    for name, fault in (("boot", None), ("scratch-fault", bp)):
        log = boot(simh, raw, fault)
        (directory / f"{name}.txt").write_text(log)
        check_log(log, len(raw), fault is not None)
        print(f"{name}:\n{log.rstrip()}")
    print("One image: clean pass, injected high RAM fault rejected, scratch restored in both cases")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("simh")
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    main(args.simh, args.directory)
