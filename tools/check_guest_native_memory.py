#!/usr/bin/env python3
"""Measure the unchanged native Luau arenas in a diagnostic Q35 boot."""
import argparse
import json
import os
from pathlib import Path
import re
import tempfile

from check_boot import firmware
from check_guest_native_source import PROMPT, READY
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

ROW = re.compile(rb"EIDOLON_MEM (compiler|vm) mapped=(\d+) live=(\d+) peak=(\d+) headers=(\d+) free=(\d+) largest=(\d+)(?: backed=(\d+) backing_peak=(\d+))?\r?\n")
FIELDS = ("mapped", "live", "peak", "headers", "free", "largest")
MIB = 1024 * 1024


def read(serial):
    rows = ROW.findall(serial.command(":mem", PROMPT))
    require([x[0] for x in rows] == [b"compiler", b"vm"], "missing or repeated arena row")
    result = {row[0].decode(): dict(zip(FIELDS + ("backed", "backing_peak"), (int(x) for x in row[1:] if x))) for row in rows}
    for arena, mapped in (("compiler", 16*MIB), ("vm", 4*MIB)):
        r = result[arena]
        require(r["mapped"] == mapped and 0 <= r["live"] <= r["peak"] <= mapped and
                0 <= r["largest"] <= r["free"] <= mapped and
                0 <= mapped-r["free"]-r["live"] <= r["headers"],
                f"inconsistent {arena} accounting: {r}")
    return result


def measure(args, code, variables, sector, demand=False):
    with tempfile.TemporaryDirectory(prefix="eid78-") as tmp:
        root = Path(tmp)
        disk = root/"state.raw"
        # Ordinary typed source: many short statements, not deep syntax.
        dense = b"local n: number = 0\n" + b"n+=1;\n"*10500
        baseline = build_image(256, {"/work/dense.luau": dense+b"return n\n",
                                     "/work/bad.luau": dense+b"local =\n"})
        disk.write_bytes(baseline)
        report = {}
        label = f"m{79 if demand else 78}-memory-{sector}"
        if args.selector == "guest-native-demand-spread":
            label = f"m80-spread-{sector}"
        with boot(args, code, variables, root/"boot", disk, sector, label) as s:
            s.command("eid", PROMPT, READY)
            report["startup"] = read(s)
            require(read(s) == report["startup"], "reporting changed metrics")
            s.command(":eval return 6*7", PROMPT, b"42\r\n")
            report["small-eval"] = read(s)
            s.command(":run dense.luau", PROMPT, b"10500\r\n")
            report["dense-source"] = read(s)
            s.command(':eval t={}; for i=1,30000 do t[i]={i,i+1} end; return t[30000][2]',
                      PROMPT, b"30001\r\n")
            report["retained-tables"] = read(s)
            s.command(":reset", PROMPT)
            report["reset"] = read(s)
            s.command(":run bad.luau", PROMPT, b"Compile error:")
            report["parse-error"] = read(s)
            s.command(":eval return 7*6", PROMPT, b"42\r\n")
            report["recovery"] = read(s)
            end = s.command(":quit", TOP, b"REVOKED runtime-error")
            if demand:
                check_demand(s, end, report)
        require(disk.read_bytes() == baseline, "benchmark modified the disk")

        big, small = report["dense-source"]["compiler"], report["small-eval"]["compiler"]
        require(big["peak"] > small["peak"] and big["peak"] > big["live"],
                "dense source did not exercise compiler high water")
        require(report["retained-tables"]["vm"]["live"] > report["startup"]["vm"]["live"] and
                report["reset"]["vm"]["live"] == report["startup"]["vm"]["live"],
                "VM retention or reset accounting incorrect")
        require(report["parse-error"]["compiler"]["peak"] > small["peak"] and
                report["recovery"]["compiler"]["peak"] < report["parse-error"]["compiler"]["peak"],
                "parse-error or recovery accounting incorrect")
        print(json.dumps({"sector": sector, "source_bytes": len(dense+b"return n\n"), "windows": report}), flush=True)
        print(f"Q35 {sector} B: independent peaks, retained heap, reset and syntax recovery; disk unchanged PASS", flush=True)
        return report


def check_demand(s, end, report):
    granule = 65536
    for window in report.values():
        for r in window.values():
            require(r["live"] <= r["backed"] <= r["backing_peak"] <= r["mapped"] and
                    r["peak"] <= r["backing_peak"] and
                    not ((r["backed"] | r["backing_peak"]) % granule),
                    "inconsistent physical backing")
    cc = report["dense-source"]["compiler"]
    vm = report["retained-tables"]["vm"]
    require(cc["backing_peak"] > cc["backed"] == report["startup"]["compiler"]["backed"] and
            vm["backed"] > report["reset"]["vm"]["backed"] == report["startup"]["vm"]["backed"],
            "compiler and VM suffixes were not returned")
    release = re.compile(rb"EIDOLON_BACKING_RELEASE before=([0-9a-f]+) peak=([0-9a-f]+) after=([0-9a-f]+)")
    match = release.search(end)
    current = sum(r["backed"] for r in report["recovery"].values()) // 4096
    expected_peak_min = (vm["backing_peak"] + report["retained-tables"]["compiler"]["backed"]) // 4096
    require(match is not None, "resident release record missing")
    before, peak, remaining = (int(x, 16) for x in match.groups())
    require(before == current and expected_peak_min <= peak < 20*MIB//4096 and remaining == 0,
            "resident page accounting disagrees with arena measurement")
    s.command("eid", PROMPT, READY)
    require(read(s) == report["startup"], "new worker did not start with baseline backing")
    s.command(":eval return 5*9", PROMPT, b"45\r\n")
    # Severe but ordinary VM allocation request. The 4 MiB limit remains.
    s.command(':eval return #string.rep("a",5*1024*1024)', PROMPT, b"not enough memory")
    s.command(":eval return 6*7", PROMPT, b"42\r\n")
    match = release.search(s.command(":quit", TOP, b"REVOKED runtime-error"))
    require(match is not None and int(match.group(3), 16)==0,
            "resident backing leaked on capacity refusal exit")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    args.selector = "guest-native-memory"
    for sector in (512, 4096):
        measure(args, code, variables, sector)
    args.selector = "guest-native-source"
    with tempfile.TemporaryDirectory(prefix="eid78-default-") as tmp:
        root = Path(tmp)
        disk = root/"state.raw"
        disk.write_bytes(build_image(160, {}, ["/work"]))
        with boot(args, code, variables, root/"boot", disk, 512, "m78-memory-disabled") as s:
            s.command("eid", PROMPT, READY)
            result = s.command(":mem", PROMPT, b"Compile error:")
            require(b"EIDOLON_MEM" not in result, "diagnostics leaked into ordinary profile")
            s.command(":eval return 42", PROMPT, b"42\r\n")
            s.command(":quit", TOP, b"REVOKED runtime-error")
    print("Ordinary native source profile: diagnostics absent, ordinary evaluation unchanged PASS", flush=True)


if __name__ == "__main__":
    main()
