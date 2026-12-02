#!/usr/bin/env python3
"""Q35 regression for the kernel log and the local console (wave 1).

Log: boot status lines are captured with sequence numbers, monotonic and
wall time and a boot identifier; commands are logged; `log save` keeps a
bounded /system/log that the host reader agrees with, is fenced while a
worker draft is pending, and is appended to by autosave before a reboot.

Console: with a VGA device the firmware framebuffer becomes a text
console. Keys typed through QEMU's PS/2 keyboard drive the same line
editor as the serial line, in the US and UK layouts, and the screen
(read back pixel by pixel against the font) shows the same text the
serial line carried.
"""

from __future__ import annotations

import argparse
import calendar
import json
import os
import socket
import time
from collections.abc import Callable, Iterator, Sequence
from contextlib import AbstractContextManager, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any, BinaryIO, Protocol, cast

import check_boot
import check_guest_packages
import check_guest_worker
import check_trial
import inspect_efs
import mkefs


class Session(Protocol):
    log: bytearray
    offset: int

    def wait(self, marker: bytes) -> bytes: ...

    def command(
        self, cmd: str, result: bytes, marker: bytes | None = None
    ) -> bytes: ...


firmware = cast(Callable[[], tuple[Path, Path]], check_boot.firmware)
boot = cast(Callable[..., AbstractContextManager[Session]], check_guest_worker.boot)
require = cast(Callable[[bool, str], None], check_trial.require)
build_image = cast(Callable[..., bytes], mkefs.build_image)
current = cast(
    Callable[[Path], tuple[int, dict[str, dict[str, Any]]]],
    check_guest_packages.current,
)
export = cast(Callable[[BinaryIO, dict[str, Any], Path], None], inspect_efs.export)
TOP: bytes = check_guest_worker.TOP
LUAU: bytes = b"luau> "
LOG_PATH: str = "/system/log"
FONT: Path = Path(__file__).resolve().parent.parent / "src" / "console_font.h"
FG: bytes = bytes.fromhex("d0d4d8")
BG: bytes = bytes.fromhex("101418")
CELL_W: int = 8
CELL_H: int = 13


def fields(line: str) -> dict[str, str]:
    pairs: dict[str, str] = {}
    for token in line.split():
        key, sep, value = token.partition("=")
        if sep:
            pairs[key] = value
    return pairs


def lines_of(out: bytes) -> list[str]:
    return [x.strip() for x in out.decode("utf-8", "replace").splitlines()]


def line_starting(out: bytes, prefix: str) -> str:
    found: list[str] = [x for x in lines_of(out) if x.startswith(prefix)]
    require(len(found) == 1, f"expected one {prefix!r} line in {out!r}")
    return found[0]


@contextmanager
def vm(
    args: argparse.Namespace,
    root: Path,
    disk: Path,
    name: str,
    extra: Sequence[str] = (),
) -> Iterator[Session]:
    run: argparse.Namespace = argparse.Namespace(**vars(args))
    run.qemu_extra = list(extra)
    code, variables = firmware()
    with boot(run, code, variables, root / name, disk, 512, f"m100-{name}") as s:
        yield s


def boot_text(s: Session) -> bytes:
    return bytes(s.log[: s.offset])


# --- Log ------------------------------------------------------------------


def parse_entry(line: str) -> tuple[dict[str, str], str]:
    """Split a formatted log line into its fixed fields and its text."""
    words: list[str] = line.split(" ", 5)
    require(len(words) == 6, f"short log line {line!r}")
    head: dict[str, str] = fields(" ".join(words[:4]))
    require(list(head) == ["boot", "seq", "mono", "wall"], f"log fields {line!r}")
    head["source"] = words[4]
    return head, words[5]


def entries(out: bytes) -> list[tuple[dict[str, str], str]]:
    return [parse_entry(x) for x in lines_of(out) if x.startswith("boot=")]


def write_draft(s: Session) -> None:
    s.command("eid", LUAU)
    out: bytes = s.command(
        'print(pcall(function() fs.begin(); fs.write("x","y"); fs.seal() end))', LUAU
    )
    require(b"true" in out, f"draft: {out!r}")
    s.command(":quit", TOP)


def log_profile(args: argparse.Namespace, root: Path) -> str:
    disk: Path = root / "log.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    base: int = calendar.timegm((2031, 7, 8, 9, 10, 11))
    rtc: tuple[str, str] = ("-rtc", "base=2031-07-08T09:10:11")
    with vm(args, root, disk, "log", rtc) as s:
        start: bytes = boot_text(s)
        boot_id: str = fields(line_starting(start, "EIDOLON_LOG ring"))["boot"]
        require(len(boot_id) == 16, f"boot id {boot_id!r}")
        require(b"EIDOLON_DISPLAY none" in start, "headless boot claimed a display")
        keyboard: str = line_starting(start, "EIDOLON_KEYBOARD")
        out: bytes = s.command("log", TOP, b"log end next=")
        got = entries(out)
        sources: list[str] = [h["source"] for h, _ in got]
        require(
            sources[:5]
            == [
                "clock.info",
                "entropy.info",
                "log.info",
                "display.info",
                "keyboard.info",
            ],
            f"boot log sources {sources}",
        )
        require([int(h["seq"]) for h, _ in got] == list(range(1, len(got) + 1)), "seq")
        require(all(h["boot"] == boot_id for h, _ in got), "boot id differs")
        require(got[0][1].startswith("EIDOLON_CLOCK tsc_hz="), got[0][1])
        require(got[4][1] == keyboard, f"{got[4][1]!r} != {keyboard!r}")
        monos: list[float] = [float(h["mono"]) for h, _ in got]
        require(monos == sorted(monos) and monos[0] > 0, f"mono {monos}")
        walls: list[int] = [
            calendar.timegm(time.strptime(h["wall"], "%Y-%m-%dT%H:%M:%SZ"))
            for h, _ in got
        ]
        require(all(base <= w <= base + 120 for w in walls), f"wall {walls}")
        s.command("time", TOP, b"time 2031-07-08T")
        last = entries(s.command("log 2", TOP, b"log end"))
        require(
            [(h["source"], t) for h, t in last]
            == [("console.debug", "command time"), ("console.debug", "command log 2")],
            f"command log {last}",
        )
        require(b"usage: log [N]" in s.command("log x", TOP), "bad count accepted")
        write_draft(s)
        refused: bytes = s.command("log save", TOP, b"EIDOLON_LOG_SAVE_REFUSED")
        require(b"worker-draft-pending" in refused, f"fence: {refused!r}")
        s.command("discard", TOP, b"draft discarded")
        saved: str = line_starting(s.command("log save", TOP), "EIDOLON_LOG_SAVED")
        through: int = int(fields(saved)["through"])
        first: bytes = s.command("log saved", TOP, b"log saved end")
        first_lines = entries(first)
        require(
            len(first_lines) == min(20, through)
            and int(first_lines[-1][0]["seq"]) == through,
            f"saved through {through}: {first!r}",
        )
        again: str = line_starting(s.command("log save", TOP), "EIDOLON_LOG_SAVED")
        require(int(fields(again)["through"]) > through, f"no new entries {again}")
        s.command("log autosave on", TOP, b"log autosave on")
        s.command("reboot", b"EIDOLON_GUEST_READY", b"EIDOLON_LOG_SAVED")
    with vm(args, root, disk, "log-again", rtc) as s:
        second: str = fields(line_starting(boot_text(s), "EIDOLON_LOG ring"))["boot"]
        require(second != boot_id, "two boots share an identifier")
        out = s.command("log saved 1000", TOP, b"log saved end")
        saved_lines = entries(out)
        boots: list[str] = [h["boot"] for h, _ in saved_lines]
        require(set(boots) == {boot_id}, f"saved boots {set(boots)}")
        texts: list[str] = [t for _, t in saved_lines]
        require("reboot requested" in texts, "autosave did not record the reboot")
        require(
            texts.count("EIDOLON_CLOCK " + got[0][1][len("EIDOLON_CLOCK ") :]) == 1,
            "a line was saved twice",
        )
        s.command("log save", TOP, b"EIDOLON_LOG_SAVED")
    _, files = current(disk)
    host_copy: Path = root / "log.txt"
    with disk.open("rb") as stream:
        export(stream, files[LOG_PATH], host_copy)
    text: bytes = host_copy.read_bytes()
    host = entries(text)
    require(text.endswith(b"\n") and len(text) <= 64 * 1024, "persisted bounds")
    require(
        [h["boot"] for h, _ in host][: len(boots)] == boots
        and {h["boot"] for h, _ in host} == {boot_id, second},
        "host reader disagrees with the saved log",
    )
    return (
        f"boot lines timed and identified, commands logged, save fenced, "
        f"{len(host)} lines over two boots read back by the host"
    )


# --- Console --------------------------------------------------------------


class Qmp:
    def __init__(self, path: Path) -> None:
        deadline: float = time.monotonic() + 20
        while True:
            try:
                self.sock: socket.socket = socket.socket(socket.AF_UNIX)
                self.sock.connect(str(path))
                break
            except OSError:
                self.sock.close()
                require(time.monotonic() < deadline, "QMP socket never appeared")
                time.sleep(0.1)
        self.sock.settimeout(20)
        self.pending: bytes = b""
        require("QMP" in self.receive(), "QMP greeting missing")
        self.run("qmp_capabilities")

    def receive(self) -> dict[str, Any]:
        while b"\n" not in self.pending:
            chunk: bytes = self.sock.recv(65536)
            require(bool(chunk), "QMP closed")
            self.pending += chunk
        line, _, self.pending = self.pending.partition(b"\n")
        return cast(dict[str, Any], json.loads(line))

    def run(self, op: str, **arguments: Any) -> Any:
        request: dict[str, Any] = {"execute": op}
        if arguments:
            request["arguments"] = arguments
        self.sock.sendall(json.dumps(request).encode() + b"\n")
        while True:
            reply: dict[str, Any] = self.receive()
            if "event" in reply:
                continue
            require("return" in reply, f"QMP {op}: {reply}")
            return reply["return"]

    def keys(self, *combos: Sequence[str]) -> None:
        for combo in combos:
            codes: list[dict[str, str]] = [{"type": "qcode", "data": k} for k in combo]
            self.run("send-key", keys=codes, **{"hold-time": 20})
            time.sleep(0.05)

    def type(self, text: str) -> None:
        names: dict[str, str] = {" ": "spc", "\r": "ret", "-": "minus", ".": "dot"}
        self.keys(*[[names.get(ch, ch)] for ch in text])


def font() -> dict[tuple[int, ...], str]:
    """Bitmap to character, from the generated header."""
    glyphs: dict[tuple[int, ...], str] = {}
    for line in FONT.read_text().splitlines():
        body, sep, comment = line.partition("}, /* U+")
        if not sep:
            continue
        rows: tuple[int, ...] = tuple(
            int(v, 16) for v in body.strip().lstrip("{").split(",")
        )
        ch: str = chr(int(comment.split()[0], 16))
        if ch.isascii() or rows not in glyphs:
            glyphs[rows] = ch
    return glyphs


def read_screen(path: Path) -> list[str]:
    """Recover the text grid from a screendump by matching cells to glyphs."""
    magic, dims, limit, pixels = path.read_bytes().split(b"\n", 3)
    width, height = (int(v) for v in dims.split())
    require(magic == b"P6" and limit == b"255", "screendump format")
    glyphs = font()
    screen: list[str] = []
    for row in range(height // CELL_H):
        text: list[str] = []
        for col in range(width // CELL_W):
            bits: list[int] = []
            inverse: list[int] = []
            for y in range(CELL_H):
                b: int = 0
                for x in range(CELL_W):
                    at: int = ((row * CELL_H + y) * width + col * CELL_W + x) * 3
                    px: bytes = pixels[at : at + 3]
                    require(px in (FG, BG), f"pixel {px.hex()} in cell {row},{col}")
                    b |= (0x80 >> x) if px == FG else 0
                bits.append(b)
                inverse.append(b ^ 0xFF)
            text.append(glyphs.get(tuple(bits)) or glyphs.get(tuple(inverse)) or "?")
        screen.append("".join(text).rstrip())
    return screen


def console_profile(args: argparse.Namespace, root: Path) -> str:
    disk: Path = root / "console.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    sock: Path = root / "qmp.sock"
    extra: tuple[str, ...] = (
        "-device",
        "VGA",
        "-qmp",
        f"unix:{sock},server=on,wait=off",
    )
    with vm(args, root, disk, "console", extra) as s:
        start: bytes = boot_text(s)
        display: dict[str, str] = fields(line_starting(start, "EIDOLON_DISPLAY"))
        require("cols" in display, f"no console: {start!r}")
        require(b"EIDOLON_KEYBOARD ps2 ready layout=us" in start, "keyboard not ready")
        q: Qmp = Qmp(sock)
        # Typed on the PS/2 keyboard, edited with Backspace and an arrow.
        s.command("echo on", TOP, b"console echo on")
        q.type("tixe")
        q.keys(["backspace"], ["backspace"], ["left"])
        q.type("me\r")
        reply: bytes = s.wait(TOP)
        time_line: str = line_starting(reply, "time ")
        # Shift and Ctrl: Ctrl-U clears the line; shifted letters fail.
        q.type("junk")
        q.keys(["ctrl", "u"])
        q.keys(["shift", "h"], ["e"], ["l"], ["p"], ["ret"])
        require(b"unknown command" in s.wait(TOP), "Shift-H was not upper case")
        # The UK layout gives a pound sign, which the editor shows and refuses.
        s.command("keyboard layout uk", TOP, b"keyboard layout=uk ps2=ready")
        q.keys(["shift", "3"], ["ret"])
        refused: bytes = s.wait(b"(printable ASCII only)")
        require(b"unsupported bytes 0xC2 0xA3" in refused, f"pound: {refused!r}")
        s.wait(TOP)  # the refused line, reprinted for editing
        q.keys(["ctrl", "u"])
        s.wait(b"\033[u\033[J")
        q.keys(["ret"])
        s.wait(TOP)
        s.command("keyboard layout us", TOP, b"keyboard layout=us")
        s.command("log 3", TOP, b"log end")
        time.sleep(1.0)
        shot: Path = root / "screen.ppm"
        q.run("screendump", filename=str(shot))
        deadline: float = time.monotonic() + 10
        while not shot.exists() or shot.stat().st_size == 0:
            require(time.monotonic() < deadline, "screendump never written")
            time.sleep(0.1)
        time.sleep(0.5)
        screen: list[str] = read_screen(shot)
        (args.build_dir / "serial" / "m100-console.ppm").write_bytes(shot.read_bytes())
    joined: str = "\n".join(screen)
    require(screen[0].startswith("EIDOLON_CLOCK tsc_hz="), f"first row {screen[0]!r}")
    require(time_line in screen, f"{time_line!r} not on screen:\n{joined}")
    require("keyboard layout=us ps2=ready" in screen, "layout reply not on screen")
    require(any("command keyboard layout us" in r for r in screen), "log not drawn")
    shown: list[str] = [r for r in screen if r]
    require(shown[-1] == "eidolon>", f"screen does not end at the prompt:\n{joined}")
    width, height = display["mode"].split("x")
    return (
        f"{display['cols']}x{display['rows']} text on a {width}x{height} framebuffer; "
        "typed keys, Backspace, Ctrl-U, Shift and the UK pound sign reach the "
        "editor; screen matches serial"
    )


def main() -> None:
    p: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--only", choices=("log", "console"))
    args: argparse.Namespace = p.parse_args()
    args.build_dir = args.build_dir.resolve()
    args.selector = "guest-native-source"
    args.memory = 512
    args.cpu = "Haswell"
    with TemporaryDirectory(prefix="eid100-") as tmp:
        root: Path = Path(tmp)
        if args.only != "console":
            print(f"Q35 log: {log_profile(args, root)} PASS", flush=True)
        if args.only != "log":
            print(f"Q35 console: {console_profile(args, root)} PASS", flush=True)


if __name__ == "__main__":
    main()
