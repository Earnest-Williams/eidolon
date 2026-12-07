#!/usr/bin/env python3
"""Eidolon starts on Q35 machines of several memory sizes and uses their memory.

Firmware loads the kernel near the top of memory. On a machine of 2 GiB or
more that is inside the program range or above 4 GiB, so the seed moves the
image down (src/seed.c). The frame pool then takes every eligible frame,
wherever it is. For each size this boots the launch image, requires most of
the machine in the pool, and runs the large-memory launches.
"""
import argparse
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_launch import MIB, STATICS, ended
from check_guest_native_source import frame_totals
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PAGE = 4096
# The first 16 MiB, firmware and the kernel image take a fixed amount;
# the pool's own records take a share.
POOL_SHARE, POOL_FIXED = 0.95, 64 * 1024 * 1024


def exercise(args, code, variables, megabytes):
    with tempfile.TemporaryDirectory(prefix="eid-sizes-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, {
            "/work/bin/launch.elf": (args.build_dir / "guest/launch-user.elf").read_bytes(),
            "/work/bin/statics.elf": (args.build_dir / "guest/launch-statics.elf").read_bytes(),
        }, stable_ids=True))
        args.memory = megabytes
        with boot(args, code, variables, root / "live", disk, 512, f"sizes-{megabytes}") as s:
            require(b"EIDOLON_GUEST_IMAGE_RANGE_REFUSED" not in s.log,
                    f"{megabytes} MiB: the kernel image was not moved below the program range")
            baseline = frame_totals(s)
            frames = baseline[0]
            require(frames * PAGE >= POOL_SHARE * megabytes * MIB - POOL_FIXED,
                    f"{megabytes} MiB: the pool holds only {frames * PAGE // MIB} MiB")
            if megabytes >= 768:
                ended(s, f"run --memory {400 * MIB} --time 60000 /work/bin/launch.elf map-big", 2, "exit",
                      (b"LAUNCH BIG MAP 400 MIB WRITTEN READ RETURNED OK",))
                ended(s, f"run --memory {STATICS} --time 60000 /work/bin/statics.elf statics", 2, "exit",
                      (b"LAUNCH STATICS 300 MIB ZERO WRITTEN READ OK",))
            ended(s, f"run --memory {8 * MIB} /work/bin/launch.elf map-anywhere", 2, "exit",
                  (b"LAUNCH MAP ANYWHERE OK",))
            require(frame_totals(s) == baseline, f"{megabytes} MiB: launches left frames behind")
            s.command("memory", TOP, b"frames total=")
        print(f"Q35 {megabytes} MiB: started, pool {frames * PAGE // MIB} MiB, large launches PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--sizes", type=int, nargs="+", default=[256, 1536, 2048, 3072, 4096, 6144],
                   help="machine memory sizes in MiB")
    args = p.parse_args()
    args.image = args.selector = "guest-native-launch"
    args.fixtures = True
    args.cpu = "max"
    args.smp = 1
    code, variables = firmware()
    for megabytes in args.sizes:
        exercise(args, code, variables, megabytes)


if __name__ == "__main__":
    main()
