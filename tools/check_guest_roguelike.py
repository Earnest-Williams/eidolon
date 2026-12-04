#!/usr/bin/env python3
"""Author, publish and play a small Luau roguelike on the native guest.

Each case types the whole session, from `eid` through the game source to the
moves, through one input device: the serial line, QEMU's PS/2 keyboard, or a
USB boot keyboard on an xHCI controller with the i8042 disabled.
"""

from __future__ import annotations

import argparse
import os
import time
from collections.abc import Callable, Iterator
from concurrent.futures import ThreadPoolExecutor
from contextlib import AbstractContextManager, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any, BinaryIO, Protocol, cast

import check_boot
import check_guest_native_console
import check_guest_native_source
import check_guest_packages
import check_guest_usb_keyboard
import check_guest_worker
import check_trial
import inspect_efs
import mkefs


class Session(Protocol):
    log: bytearray
    offset: int
    vm: Any

    def wait(self, marker: bytes) -> bytes: ...


class Keys(Protocol):
    def run(self, op: str, **arguments: Any) -> Any: ...


firmware = cast(Callable[[], tuple[Path, Path]], check_boot.firmware)
boot = cast(Callable[..., AbstractContextManager[Session]], check_guest_worker.boot)
require = cast(Callable[[bool, str], None], check_trial.require)
build_image = cast(Callable[..., bytes], mkefs.build_image)
current = cast(
    Callable[[Path], tuple[int, dict[str, dict[str, Any]]]],
    check_guest_packages.current,
)
export = cast(Callable[[BinaryIO, dict[str, Any], Path], None], inspect_efs.export)
frame_totals = cast(Callable[[Session], Any], check_guest_native_source.frame_totals)
pipe_qmp = cast(
    Callable[[Path], AbstractContextManager[Keys]],
    check_guest_usb_keyboard.PipeQmp,
)
TOP: bytes = check_guest_worker.TOP
PROMPT: bytes = check_guest_native_source.PROMPT
READY: bytes = check_guest_native_source.READY
PASTE: bytes = check_guest_native_console.PASTE

FILE: str = "roguelike.luau"
ASK: bytes = b"publish? [y/N] "
SOURCE: Path = Path(__file__).with_name("fixtures") / "serial-roguelike.luau"
LOSS: bytes = b"move,key,trap,move,dead,over | dead hp=0 key=1 pos=4,2 turns=5\r\n"
WIN: bytes = (
    b"wall,move,locked,move,move,key,combat,move,move,move,win,over"
    b" | won hp=1 key=1 pos=2,4 turns=11\r\n"
)
TURN: bytes = (
    b"#######\r\n#.@k^.#\r\n#..g#.#\r\n#>....#\r\n#.....#\r\n#######\r\n"
    b"move\talive hp=2 key=0 pos=3,2 turns=1\r\n"
)

# US layout: the guest's default. Each character is one chord of QEMU qcodes.
# fmt: off
PLAIN: dict[str, str] = {
    " ": "spc", "\r": "ret", "\n": "ret", "\t": "tab", "-": "minus", "=": "equal",
    "[": "bracket_left", "]": "bracket_right", "\\": "backslash",
    ";": "semicolon", "'": "apostrophe", "`": "grave_accent", ",": "comma",
    ".": "dot", "/": "slash",
}
# fmt: on
# fmt: off
SHIFTED: dict[str, str] = {
    "!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7",
    "*": "8", "(": "9", ")": "0", "_": "minus", "+": "equal",
    "{": "bracket_left", "}": "bracket_right", "|": "backslash",
    ":": "semicolon", '"': "apostrophe", "~": "grave_accent", "<": "comma",
    ">": "dot", "?": "slash",
}
# fmt: on
# Hold time (ms) and the pause after each chord (s), per device. QEMU
# paces each chord on its own input queue, which silently drops events past
# a fixed depth; the pause keeps that queue short. A USB boot keyboard queues
# at most 16 key events and hands over one per report, and the guest reads
# a report each endpoint period (8 ms here) while it waits for input, so USB
# typing stays below that rate: about 90 events a second for shifted keys.
PACE: dict[str, tuple[int, float]] = {"ps2": (8, 0.022), "usb": (15, 0.045)}


def chord(ch: str) -> list[str]:
    if ch.isascii() and (ch.islower() or ch.isdigit()):
        return [ch]
    if ch.isascii() and ch.isupper():
        return ["shift", ch.lower()]
    if ch in PLAIN:
        return [PLAIN[ch]]
    require(ch in SHIFTED, f"no US key for {ch!r}")
    return ["shift", SHIFTED[ch]]


class Typist:
    """Send console input through one device; read replies from the serial log."""

    def __init__(
        self, session: Session, keys: Keys | None, pace: tuple[int, float] = (0, 0.0)
    ) -> None:
        self.session: Session = session
        self.keys: Keys | None = keys
        self.hold_ms: int = pace[0]
        self.pause_s: float = pace[1]

    def send(self, text: str) -> None:
        if self.keys is None:
            self.session.vm.stdin.write(text.encode())
            self.session.vm.stdin.flush()
            return
        for ch in text:
            codes: list[dict[str, str]] = [
                {"type": "qcode", "data": k} for k in chord(ch)
            ]
            self.keys.run("send-key", keys=codes, **{"hold-time": self.hold_ms})
            time.sleep(self.pause_s)

    def command(self, line: str, result: bytes, marker: bytes | None = None) -> bytes:
        self.send(line + "\r")
        got: bytes = self.session.wait(result)
        if marker is not None:
            require(marker in got, f"{line}: {marker!r} not found in {got!r}")
        return got

    def serial(self, line: str, result: bytes) -> bytes:
        """Type one line on the serial console, whatever the case's device."""
        self.session.vm.stdin.write(line.encode() + b"\r")
        self.session.vm.stdin.flush()
        return self.session.wait(result)

    def reply(self, line: str, expected: bytes) -> None:
        got: bytes = self.command(line, PROMPT)
        require(got == expected + PROMPT, f"{line}: expected {expected!r}, got {got!r}")


@contextmanager
def console(
    args: argparse.Namespace,
    code: Path,
    variables: Path,
    root: Path,
    disk: Path,
    sector: int,
    device: str,
    name: str,
) -> Iterator[Typist]:
    run: argparse.Namespace = argparse.Namespace(**vars(args))
    run.qmp_pipe = device != "serial"
    if device == "usb":
        run.machine = args.machine + ",i8042=off"
        run.qemu_extra = [
            "-device",
            "qemu-xhci,id=xhci,bus=pcie.0,addr=0x08",
            "-device",
            "usb-kbd,id=keyboard,bus=xhci.0",
        ]
    with boot(run, code, variables, root, disk, sector, name) as session:
        start: bytes = bytes(session.log[: session.offset])
        if device == "serial":
            yield Typist(session, None)
            return
        wanted: bytes = (
            b"EIDOLON_USB_KEYBOARD ready"
            if device == "usb"
            else b"EIDOLON_KEYBOARD ps2 ready"
        )
        require(wanted in start, f"{device}: keyboard not ready in {start[-2000:]!r}")
        if device == "usb":
            require(b"EIDOLON_KEYBOARD ps2 ready" not in start, "usb: PS/2 also bound")
        with pipe_qmp(root / "qmp") as keys:
            yield Typist(session, keys, PACE[device])


def author(typist: Typist, disk: Path, original: bytes, source: bytes) -> None:
    resident: Any = frame_totals(typist.session)
    typist.command("eid", PROMPT, READY)
    typist.reply("rogue", b"nil\r\n")
    typist.command(":paste " + FILE, PASTE)
    typist.send(source.decode() + ":end\n")
    staged: bytes = typist.session.wait(PROMPT)
    sealed: bytes = b"paste sealed; :run it now, :commit to publish\r\n" + PROMPT
    require(staged == sealed, f"paste did not seal: {staged!r}")
    # Read your own writes: the sealed paste runs before publication.
    typist.reply(":run " + FILE, b"")
    typist.reply('rogue.play(0,"eeewse",true)', LOSS)
    require(disk.read_bytes() == original, "running the draft wrote to the disk")
    # Publish from inside the shell: the console decides, not the worker.
    if typist.keys is None:
        typist.command(":commit", ASK, b"EIDOLON_PUBLISH_REQUEST")
    else:
        # The question is answered at the keyboard even while the program
        # holds raw keys, and the capture comes back with the kept draft.
        typist.reply("keyboard.capture(true)", b"true\r\n")
        asked: bytes = typist.serial(":commit", ASK)
        require(b"EIDOLON_PUBLISH_REQUEST" in asked, f"no request: {asked!r}")
    declined: bytes = typist.command("n", PROMPT)
    require(
        b"EIDOLON_PUBLISH_DECLINED draft kept" in declined
        and declined.endswith(b"not published\r\n" + PROMPT),
        f"a declined request did not keep the draft: {declined!r}",
    )
    require(disk.read_bytes() == original, "a declined request wrote to the disk")
    if typist.keys is not None:
        typist.send("x")
        # Releasing the answer's Enter may arrive after capture resumes.
        drain: str = (
            "local e repeat e=keyboard.next(1000) "
            'until not e or (e.key=="x" and e.down) print(e and e.key)'
        )
        key: bytes = typist.serial(drain, PROMPT)
        require(key == b"x\r\n" + PROMPT, f"capture was not restored: {key!r}")
        typist.serial("keyboard.capture(false)", PROMPT)
    typist.command(":commit", ASK)
    approved: bytes = typist.command("y", PROMPT)
    require(
        b"PUBLISHED generation=0002" in approved
        and approved.endswith(b"published\r\n" + PROMPT),
        f"an approved request did not publish: {approved!r}",
    )
    # The same shell carries on, with a fresh session and no draft.
    typist.reply(":run " + FILE, b"")
    typist.reply('rogue.play(0,"eeewse",true)', LOSS)
    refusal: bytes = b"EIDOLON_PUBLISH_REFUSED no sealed draft"
    typist.command(":commit", PROMPT, refusal)
    typist.command(":quit", TOP, b"no sealed draft")
    require(
        frame_totals(typist.session) == resident,
        "authoring worker did not return its frames",
    )


def play(typist: Typist) -> None:
    resident: Any = frame_totals(typist.session)
    typist.command("eid", PROMPT, READY)
    typist.reply("rogue", b"nil\r\n")
    typist.reply(":run " + FILE, b"")
    typist.reply('rogue.play(0,"wssneesswwse",true)', WIN)
    typist.reply('rogue.play(0,"eeewse",true)', LOSS)
    typist.reply('rogue.draw(rogue.new(1)):split("\\n")[3]', b"#..g.##\r\n")
    typist.reply("dungeon=rogue.new(0)", b"")
    typist.reply('rogue.turn(dungeon,"e")', TURN)
    typist.command(":quit", TOP, b"no sealed draft")
    require(
        frame_totals(typist.session) == resident,
        "play worker did not return its frames",
    )


def exercise(
    args: argparse.Namespace,
    code: Path,
    variables: Path,
    sector: int,
    device: str,
    source: bytes,
) -> None:
    label: str = f"roguelike-{device}-{sector}"
    with TemporaryDirectory(prefix="eid-roguelike-") as folder:
        root: Path = Path(folder)
        disk: Path = root / "state.raw"
        disk.write_bytes(build_image(224, {}, dirs=("/work",)))
        original: bytes = disk.read_bytes()
        where: tuple[Path, Path, Path, Path, int, str] = (
            code,
            variables,
            root / "author",
            disk,
            sector,
            device,
        )
        with console(args, *where, label + "-author") as typist:
            author(typist, disk, original, source)

        generation, index = current(disk)
        require(
            generation == 2 and "/work/" + FILE in index,
            "file was not published once",
        )
        exported: Path = root / "export.luau"
        with disk.open("rb") as stream:
            export(stream, index["/work/" + FILE], exported)
        require(
            exported.read_bytes() == source,
            "stored source does not match the entered bytes",
        )
        committed: bytes = disk.read_bytes()

        played: tuple[Path, Path, Path, Path, int, str] = (
            code,
            variables,
            root / "play",
            disk,
            sector,
            device,
        )
        with console(args, *played, label + "-play") as typist:
            play(typist)
        require(disk.read_bytes() == committed, "playing wrote to the guest disk")
    print(
        f"Q35 roguelike {device} {sector}: source typed at the console, run before "
        "publication, in-shell publish declined then approved, cold headless "
        "win/loss, ASCII turn, unchanged disk and returned frames PASS",
        flush=True,
    )


CASES: tuple[tuple[str, int], ...] = (
    ("serial", 512),
    ("serial", 4096),
    ("ps2", 512),
    ("usb", 4096),
)


def main() -> None:
    parser: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument(
        "--input",
        choices=("all", "serial", "ps2", "usb"),
        default="all",
        help="which device types the session (default: every case)",
    )
    args: argparse.Namespace = parser.parse_args()
    args.selector = "guest-native-source"
    code, variables = firmware()
    source: bytes = SOURCE.read_bytes()
    require(
        source.endswith(b"\n")
        and b"\r" not in source
        and source.isascii()
        and not any(line.startswith(b":") for line in source.splitlines()),
        "fixture must be ASCII paste text terminated by LF, without console commands",
    )
    for ch in source.decode():
        chord(ch)  # every byte must be typeable on the US layout
    cases: list[tuple[str, int]] = [
        case for case in CASES if args.input in ("all", case[0])
    ]
    with ThreadPoolExecutor(max_workers=len(cases)) as pool:
        jobs = [
            pool.submit(exercise, args, code, variables, sector, device, source)
            for device, sector in cases
        ]
        for job in jobs:
            job.result()


if __name__ == "__main__":
    main()
