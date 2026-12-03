#!/usr/bin/env python3
"""Author, publish and play a small Luau roguelike on the native guest."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
from tempfile import TemporaryDirectory

from check_boot import firmware
from check_guest_native_console import PASTE, send
from check_guest_native_source import PROMPT, READY, frame_totals
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from inspect_efs import export
from mkefs import build_image

FILE = "roguelike.luau"
SOURCE = Path(__file__).with_name("fixtures") / "serial-roguelike.luau"


def reply(serial, command, expected):
    got = serial.command(command, PROMPT)
    require(got == expected + PROMPT, f"{command}: expected {expected!r}, got {got!r}")


def exercise(args, code, variables, sector, source):
    label = f"roguelike-{sector}"
    with TemporaryDirectory(prefix="eid-roguelike-") as folder:
        root = Path(folder)
        disk = root / "state.raw"
        disk.write_bytes(build_image(224, {}, dirs=("/work",)))
        original = disk.read_bytes()
        with boot(args, code, variables, root / "author", disk, sector, label + "-author") as serial:
            resident = frame_totals(serial)
            serial.command("eid", PROMPT, READY)
            reply(serial, "rogue", b"nil\r\n")
            serial.command(":paste " + FILE, PASTE)
            send(serial, source + b":end\n")
            staged = serial.wait(PROMPT)
            require(staged == b"paste sealed; :quit then commit to publish\r\n" + PROMPT,
                    f"paste did not seal: {staged!r}")
            serial.command(":quit", TOP, b"DRAFT_READY")
            require(frame_totals(serial) == resident, "authoring worker did not return its frames")
            require(disk.read_bytes() == original, "source reached disk without controller approval")
            serial.command("commit", TOP, b"PUBLISHED generation=0002")

        generation, index = current(disk)
        require(generation == 2 and "/work/" + FILE in index, "file was not published once")
        exported = root / "export.luau"
        with disk.open("rb") as stream:
            export(stream, index["/work/" + FILE], exported)
        require(exported.read_bytes() == source, "stored source does not match the entered bytes")
        committed = disk.read_bytes()

        with boot(args, code, variables, root / "play", disk, sector, label + "-play") as serial:
            resident = frame_totals(serial)
            serial.command("eid", PROMPT, READY)
            reply(serial, "rogue", b"nil\r\n")
            reply(serial, ":run " + FILE, b"")
            reply(serial, 'rogue.play(0,"wssneesswwse",true)',
                  b"wall,move,locked,move,move,key,combat,move,move,move,win,over"
                  b" | won hp=1 key=1 pos=2,4 turns=11\r\n")
            reply(serial, 'rogue.play(0,"eeewse",true)',
                  b"move,key,trap,move,dead,over | dead hp=0 key=1 pos=4,2 turns=5\r\n")
            reply(serial, "rogue.draw(rogue.new(1)):split(\"\\n\")[3]",
                  b"#..g.##\r\n")
            reply(serial, "dungeon=rogue.new(0)", b"")
            reply(serial, 'rogue.turn(dungeon,"e")',
                  b"#######\r\n#.@k^.#\r\n#..g#.#\r\n#>....#\r\n#.....#\r\n#######\r\n"
                  b"move\talive hp=2 key=0 pos=3,2 turns=1\r\n")
            serial.command(":quit", TOP, b"no sealed draft")
            require(frame_totals(serial) == resident, "play worker did not return its frames")
        require(disk.read_bytes() == committed, "playing wrote to the guest disk")
    print(f"Q35 roguelike {sector}: console-authored Luau, cold headless win/loss, "
          "ASCII turn, unchanged disk and returned frames PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    args.selector = "guest-native-source"
    code, variables = firmware()
    source = SOURCE.read_bytes()
    require(source.endswith(b"\n") and b"\r" not in source and source.isascii() and
            not any(line.startswith(b":") for line in source.splitlines()),
            "fixture must be ASCII paste text terminated by LF, without console commands")
    with ThreadPoolExecutor(max_workers=2) as pool:
        for case in [pool.submit(exercise, args, code, variables, sector, source)
                     for sector in (512, 4096)]:
            case.result()


if __name__ == "__main__":
    main()
