#!/usr/bin/env python3
"""Compare actual on-demand Q35 page backing to the eager M78 control."""
import argparse
import os
import re
from pathlib import Path
import struct

from check_boot import firmware
from check_guest_native_memory import measure
from check_trial import require


def image_bytes(path):
    boot = path.read_bytes()
    pe, = struct.unpack_from("<I", boot, 0x3c)
    require(boot[:2] == b"MZ" and boot[pe:pe+4] == b"PE\0\0", "not a PE image")
    return struct.unpack_from("<I", boot, pe+24+56)[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--spread", action="store_true", help="require actual use of separated frame spans")
    args = p.parse_args()
    code, variables = firmware()
    eager, lazy = ("guest-native-memory", "guest-native-demand")
    if args.spread:
        lazy += "-spread"
    old, new = (image_bytes(args.build_dir/profile/"BOOTX64.EFI") for profile in (eager, lazy))
    # The demand variant no longer embeds the static 4 MiB executable window
    # or static 1 MiB stack. Allow bounded overhead for allocator descriptors and lease tables.
    require(44*1024*1024 < old-new < 46*1024*1024, "static arena, image, or stack backing still reserved")
    print(f"EFI loaded image: eager {old} B, demand {new} B, removed {old-new} B PASS", flush=True)
    for sector in (512, 4096):
        args.selector = eager
        control = measure(args, code, variables, sector)
        args.selector = lazy
        trial = measure(args, code, variables, sector, demand=True)
        if args.spread:
            line = args.build_dir/"serial"/f"m39-m80-spread-{sector}.log"
            releases = re.findall(rb"EIDOLON_BACKING_RELEASE before=([0-9a-f]+) peak=([0-9a-f]+) "
                                  rb"after=([0-9a-f]+) extents=([0-9a-f]+)", line.read_bytes())
            require(len(releases)==2, "spread release records missing")
            _, peak_pages, left, mask = (int(x, 16) for x in releases[0])
            require(peak_pages>256 and left==0 and mask.bit_count()>=4,
                    "workload did not use and return non-contiguous physical spans")
            print(f"Q35 spread {sector} B: used {mask.bit_count()} separate spans, "
                  f"peak {peak_pages} physical pages, zero left PASS", flush=True)
        for window in control:
            for arena in control[window]:
                r = dict(trial[window][arena])
                del r["backed"]
                del r["backing_peak"]
                require(r == control[window][arena], f"allocator behavior changed: {window}/{arena}")
        startup = sum(r["backed"] for r in trial["startup"].values())
        require(startup < 1024*1024, "startup backing did not shrink")
        print(f"Q35 demand {sector} B: identical arena behavior; {startup} B backing at startup, "
              "compiler trim, VM reset, physical return, clean restart and OOM recovery PASS", flush=True)


if __name__ == "__main__":
    main()
