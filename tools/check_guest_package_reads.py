#!/usr/bin/env python3
"""Count verified reads for a 64 KiB module through both Luau profiles."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import tempfile
from types import SimpleNamespace

from check_boot import firmware
from check_guest_packages import inbox
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


def stats(serial):
    output = serial.command("pkg read-stats", TOP)
    match = re.search(rb"verified=([0-9a-f]+) continuation=([0-9a-f]+)", output)
    require(match, f"no package read counts: {output!r}")
    return tuple(int(item, 16) for item in match.groups())


def check_import(serial, prompt):
    serial.command("eid", prompt)
    # The answer sits at the very end of the last IPC slice.
    serial.command('print(require("large"),require("large"))', prompt, b"12345\t12345\r\n")
    serial.command(":quit", TOP, b"no sealed draft")


def exercise(args, code, variables, logical):
    profiles = [
        ("guest-native-source", b"luau> ", "native"),
        ("guest-package-recode", b"eid> ", "compatibility"),
    ]
    if logical == 4096:
        profiles.reverse()
    with tempfile.TemporaryDirectory(prefix=f"eid65-{logical}-") as tmp:
        root = Path(tmp)
        image = root / "state.raw"
        last = b"\nreturn 12345\n"
        helper = b"--" + b"x" * (65536 - 2 - len(last)) + last
        fixtures = inbox("1", {"main.luau": b'return require("./large.luau")\n',
                               "large.luau": helper}, name="large")
        image.write_bytes(build_image(512, fixtures))
        for index, (selector, prompt, name) in enumerate(profiles):
            guest = SimpleNamespace(**vars(args), selector=selector)
            before = image.read_bytes()
            with boot(guest, code, variables, root / name, image, logical,
                      f"m65-{logical}-{name}") as serial:
                require(stats(serial) == (0, 0), "fresh boot leaked previous transfer counts")
                if index == 0:
                    serial.command('install-checked large 1 require("large")==12345',
                                   TOP, b"INSTALLED large 1 generation=0002")
                    require(stats(serial) == (2, 15), "unexpected checked-install read count")
                base = stats(serial)
                check_import(serial, prompt)
                got = stats(serial)
                require(got == (base[0] + 2, base[1] + 15), "module re-read or not fully sliced")
            if index:
                require(image.read_bytes() == before, "cold import modified the disk")
            print(f"Q35 {name} package reads {logical}: one verified read for 64 KiB, "
                  "15 continuation slices, cached repeat, cross-profile cold import PASS", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = p.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for task in [pool.submit(exercise, args, code, variables, w) for w in (512, 4096)]:
            task.result()


if __name__ == "__main__":
    main()
