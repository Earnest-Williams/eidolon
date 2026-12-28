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
evaluate = cast(Callable[[BinaryIO], dict[str, Any]], inspect_efs.evaluate)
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
    sector: int = 512,
    injection: Path | None = None,
) -> Iterator[Session]:
    run: argparse.Namespace = argparse.Namespace(**vars(args))
    run.qemu_extra = list(extra)
    run.state_injection = injection
    code, variables = firmware()
    with boot(run, code, variables, root / name, disk, sector, f"m100-{name}") as s:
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
        s.command("log 4", TOP, b"log end")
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


def cpu_seconds(pid: int) -> float:
    """User plus system CPU time of a process, from /proc."""
    stat: list[str] = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return (int(stat[11]) + int(stat[12])) / os.sysconf("SC_CLK_TCK")


def keys_profile(args: argparse.Namespace, root: Path) -> str:
    """IRQ1 and IRQ4 through the I/O APIC, an idle HLT, and key events
    delivered to a Luau program, including while it is running."""
    disk: Path = root / "keys.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    sock: Path = root / "keys.sock"
    extra: tuple[str, ...] = ("-qmp", f"unix:{sock},server=on,wait=off")
    with vm(args, root, disk, "keys", extra) as s:
        routes: dict[str, str] = fields(
            line_starting(boot_text(s), "EIDOLON_INTERRUPTS")
        )
        require(
            routes.get("keyboard") == "irq" and routes.get("idle") == "hlt",
            f"routing {routes}",
        )
        q: Qmp = Qmp(sock)
        # An idle prompt sleeps: QEMU should use well under a CPU.
        time.sleep(1.0)
        pid: int = cast(Any, s).vm.pid
        before: float = cpu_seconds(pid)
        time.sleep(3.0)
        idle: float = (cpu_seconds(pid) - before) / 3.0
        require(idle < 0.5, f"idle prompt used {idle:.2f} CPU")
        # Keys typed at the prompt wake the HLT through IRQ1.
        q.type("time\r")
        s.wait(b"time ")
        s.wait(TOP)
        counts: dict[str, str] = fields(
            line_starting(s.command("interrupts", TOP), "interrupts ")
        )
        require(
            counts["keyboard"] == "irq"
            and int(counts["wake_keyboard"]) >= 5
            and int(counts["wake_serial"]) > 0,
            f"interrupts {counts}",
        )
        s.command("eid", LUAU)
        # A program waits for keys: events, not text, with modifiers.
        script: str = (
            "keyboard.capture(true); local t={}; "
            "repeat local e=keyboard.next(20000); if not e then break end; "
            't[#t+1]=e.key..(e.down and "+" or "-")..(e.text or "")..'
            '(e.shift and "S" or "") until e.key=="enter" and not e.down; '
            'print("KEYS "..table.concat(t," "))'
        )
        s.vm.stdin.write(script.encode() + b"\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        time.sleep(0.5)
        q.keys(["shift", "a"], ["b"], ["up"], ["ret"])
        got: str = line_starting(s.wait(LUAU), "KEYS ")
        events: list[str] = got.split()[1:]
        for want in ("shift+S", "a+AS", "a-S", "b+b", "up+", "up-", "enter+", "enter-"):
            require(want in events, f"{want!r} missing from {events}")
        require("shift-" in events, f"no shift release in {events}")
        # Keys pressed while the program computes are read by the IRQ1
        # exit and wait for it.
        # Compute in chunks until the key is in the queue (read there by the
        # IRQ1 exit) or 0.8 s pass, well inside the per-input deadline.
        busy: str = (
            "keyboard.capture(true); local t=os.clock(); local e; repeat "
            "local x=0; for i=1,150000 do x+=i%7 end; e=keyboard.next(0) "
            "until e or os.clock()-t>0.8; "
            'print("BUSY", e and e.key or "none", e and e.down)'
        )
        s.vm.stdin.write(busy.encode() + b"\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        time.sleep(0.1)
        q.keys(["z"])
        out: bytes = s.wait(LUAU)
        require(b"BUSY\tz\ttrue" in out, f"busy program: {out!r}")
        timeout: bytes = s.command(
            "print(keyboard.capture(true), keyboard.next(50))", LUAU
        )
        require(b"true\tnil" in timeout, f"timeout: {timeout!r}")
        require(b"us" in s.command("print(keyboard.layout())", LUAU), "layout")
        s.command(":quit", TOP)
        # The session ended: keys are text for the line editor again.
        q.type("time\r")
        s.wait(b"time ")
        s.wait(TOP)
        after: dict[str, str] = fields(
            line_starting(s.command("interrupts", TOP), "interrupts ")
        )
        # Apply the named profile to actual input translation, not just
        # the string returned by keyboard.layout().
        s.command("set sandbox typing keyboard.layout uk", TOP, b"profile=typing keyboard.layout=uk")
        s.command("eid typing", LUAU)
        script = (
            'keyboard.capture(true); print("SBOX_KEY_READY"); '
            'local e; repeat e=keyboard.next(3000) until not e or e.key=="3" and e.down; '
            'print("SBOX_KEY", e and string.byte(e.text,1), e and string.byte(e.text,2))'
        )
        s.vm.stdin.write(script.encode() + b"\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        s.wait(b"SBOX_KEY_READY")
        q.keys(["shift", "3"])
        got = s.wait(LUAU)
        require(b"SBOX_KEY\t194\t163" in got, f"profile key translation: {got!r}")
        s.command(":quit", TOP)
        s.command("keyboard layout", TOP, b"keyboard layout=us")
    require(int(after["exit_keyboard"]) > 0, f"no IRQ1 exit from ring 3: {after}")
    return (
        f"IRQ1 and IRQ4 routed, idle prompt at {idle:.2f} CPU; "
        f"{after['wake_keyboard']} keyboard wakes, {after['exit_keyboard']} "
        "ring-3 exits; key events reach Luau, including while it computes"
    )


def settings_profile(args: argparse.Namespace, root: Path) -> str:
    """System settings: typed, validated, fenced, published, audited in the
    log, applied at boot, and readable by the host."""
    disk: Path = root / "settings.raw"
    seeded: bytes = b"future.key=7\nlog.console=warn\n"
    disk.write_bytes(
        build_image(224, {"/work/seed": b"seed", "/system/settings": seeded})
    )
    with vm(args, root, disk, "settings") as s:
        start: str = line_starting(boot_text(s), "EIDOLON_SETTINGS")
        require(start == "EIDOLON_SETTINGS system=1 ignored=1", start)
        # The log is the source: at log.console=warn, an info line logged
        # after the settings load is in the log but not on the serial line.
        require(b"EIDOLON_INTERRUPTS" not in boot_text(s), "info line shown at warn")
        hidden: bytes = s.command("log 40", TOP, b"log end")
        require(
            any(
                h["source"] == "kernel.info" and t.startswith("EIDOLON_INTERRUPTS")
                for h, t in entries(hidden)
            ),
            f"routing report not logged: {hidden!r}",
        )
        listing: list[str] = lines_of(s.command("settings", TOP))
        shown: dict[str, str] = {
            x.split()[1].split("=")[0]: x.split()[1].split("=")[1] + " " + x.split()[2]
            for x in listing
            if x.startswith("setting ")
        }
        require(
            shown
            == {
                "keyboard.layout": "us level=default",
                "keyboard.layout_locked": "off level=default",
                "launch.calls_per_period": "16384 level=default",
                "launch.draft_bytes": "1048576 level=default",
                "launch.output_per_period": "73728 level=default",
                "log.autosave": "off level=default",
                "log.console": "warn level=system",
                "log.save_bytes": "65536 level=default",
                "model.wait_seconds": "300 level=default",
                "replay.log_bytes": "1048576 level=default",
                "replay.record": "off level=default",
                "replay.record_locked": "off level=default",
                "storage.interrupts": "on level=default",
            },
            f"settings {shown}",
        )
        bad: bytes = s.command("set log.save_bytes 100", TOP)
        require(b"setting refused: log.save_bytes cannot be 100" in bad, f"{bad!r}")
        require(b"unknown setting nope" in s.command("set nope 1", TOP), "unknown key")
        s.command("eid", LUAU)
        s.command(
            'print(pcall(function() fs.begin(); fs.write("x","y"); fs.seal() end))',
            LUAU,
        )
        s.command(":quit", TOP)
        fenced: bytes = s.command("set keyboard.layout uk", TOP)
        require(
            b"EIDOLON_SETTING_REFUSED keyboard.layout worker-draft-pending" in fenced,
            f"fence {fenced!r}",
        )
        s.command("discard", TOP, b"draft discarded")
        changed: str = line_starting(
            s.command("set keyboard.layout uk", TOP), "EIDOLON_SETTING "
        )
        require(
            fields(changed)["was"] == "us" and fields(changed)["by"] == "controller",
            changed,
        )
        audit: bytes = s.command("log 3", TOP, b"log end")
        require(
            any(t == changed for _, t in entries(audit)),
            f"change not in the log: {audit!r}",
        )
        s.command("keyboard layout", TOP, b"keyboard layout=uk")
        s.command("log autosave on", TOP, b"log autosave on")
        # At debug, the log's command entries reach the serial line too.
        s.command("set log.console debug", TOP, b"log.console=debug")
        require(b"command time" in s.command("time", TOP), "debug entry not shown")
    _, files = current(disk)
    stored: Path = root / "settings.txt"
    with disk.open("rb") as stream:
        export(stream, files["/system/settings"], stored)
    text: bytes = stored.read_bytes()
    require(
        text
        == b"keyboard.layout=uk\nlog.autosave=on\nlog.console=debug\nfuture.key=7\n",
        f"store {text!r}",
    )
    with vm(args, root, disk, "settings-again") as s:
        again: str = line_starting(boot_text(s), "EIDOLON_SETTINGS")
        require(again == "EIDOLON_SETTINGS system=3 ignored=1", again)
        require(b"EIDOLON_INTERRUPTS" in boot_text(s), "info line hidden at debug")
        s.command("keyboard layout", TOP, b"keyboard layout=uk")
        s.command(
            "unset keyboard.layout", TOP, b"keyboard.layout=us level=default was=uk"
        )
        s.command("keyboard layout", TOP, b"keyboard layout=us")
    return (
        "typed keys validated and fenced; changes published, audited in the log, "
        "applied after reboot and read back by the host; unknown keys kept"
    )


def sandbox_settings_profile(args: argparse.Namespace, root: Path, sector: int) -> str:
    """Controller-controlled named launch profiles, not persisted workers."""
    disk: Path = root / f"sandbox-settings-{sector}.raw"
    beta = "/system/sandbox.beta"
    broken = "/system/sandbox.broken"
    gamma = "/system/sandbox.gamma"
    disk.write_bytes(build_image(224, {
        "/work/seed": b"seed",
        beta: b"future.key=7\nstorage.interrupts=off\nkeyboard.layout_locked=on\n",
        broken: b"not a settings record\n",
        # A newer build's layout value: unreadable here, so it looks inherited.
        gamma: b"keyboard.layout=fr\n",
    }))

    def launch_layout(s: Session, launch: str, expected: str) -> None:
        s.command(launch, LUAU)
        s.command('print("SBOX_LAYOUT", keyboard.layout())', LUAU,
                  f"SBOX_LAYOUT\t{expected}".encode())
        s.command(":quit", TOP)

    with vm(args, root, disk, f"sandbox-settings-{sector}", sector=sector) as s:
        before_unset = disk.read_bytes()
        for profile in ("absent", "beta"):
            reply = s.command(f"unset sandbox {profile} keyboard.layout", TOP,
                              f"profile={profile} keyboard.layout=us level=default".encode())
            require(b"by=controller generation=" not in reply, "absent override was published")
        require(disk.read_bytes() == before_unset, "unsetting absent overrides wrote to disk")
        # Unsetting must still remove a value only a newer build can read.
        s.command("unset sandbox gamma keyboard.layout", TOP,
                  b"profile=gamma keyboard.layout=us level=default by=controller generation=")
        s.command("settings sandbox alpha", TOP, b"profile=alpha keyboard.layout=us level=default")
        s.command("set sandbox alpha keyboard.layout uk", TOP,
                  b"profile=alpha keyboard.layout=uk level=sandbox by=controller")
        s.command("settings sandbox beta", TOP, b"profile=beta keyboard.layout=us level=default")
        s.command("set sandbox beta keyboard.layout us", TOP,
                  b"profile=beta keyboard.layout=us level=sandbox by=controller")
        s.command("set sandbox alpha storage.interrupts off", TOP,
                  b"profile=alpha key-not-sandbox-scoped")
        s.command("set sandbox alpha keyboard.layout_locked on", TOP,
                  b"profile=alpha key-not-sandbox-scoped")
        s.command("set sandbox ../alpha keyboard.layout us", TOP, b"sandbox profile must be")
        s.command("set sandbox broken keyboard.layout us", TOP,
                  b"profile=broken profile-unreadable")
        s.command("keyboard layout", TOP, b"keyboard layout=us")
        launch_layout(s, "eid alpha", "uk")
        s.command("keyboard layout", TOP, b"keyboard layout=us")
        launch_layout(s, "eid beta", "us")
        launch_layout(s, "eid broken", "us")
        launch_layout(s, "eid", "us")
        s.command("eid alpha", LUAU)
        s.command('print("SBOX_READ", pcall(function() fs.read("/system/sandbox.beta") end))',
                  LUAU, b"SBOX_READ\tfalse")
        s.command('print("SBOX_WRITE", pcall(function() fs.begin(); fs.write("x","y"); fs.seal() end))',
                  LUAU, b"SBOX_WRITE\ttrue")
        s.command(":quit", TOP)
        s.command("set sandbox alpha keyboard.layout us", TOP, b"profile=alpha worker-draft-pending")
        s.command("discard", TOP, b"draft discarded")
        s.command("set keyboard.layout_locked on", TOP, b"keyboard.layout_locked=on")
        s.command("settings sandbox alpha", TOP, b"profile=alpha keyboard.layout=us level=default locked=system")
        s.command("set sandbox alpha keyboard.layout us", TOP, b"profile=alpha locked-by-system")
        launch_layout(s, "eid alpha", "us")
        # A system-level change applies to the controller and to the locked profile.
        s.command("set keyboard.layout uk", TOP, b"keyboard.layout=uk")
        launch_layout(s, "eid beta", "uk")
        s.command("keyboard layout", TOP, b"keyboard layout=uk")

    # New QEMU process: the system lock persists, and removing it
    # reveals both separate profile values from the original boot.
    with vm(args, root, disk, f"sandbox-settings-cold-{sector}", sector=sector) as s:
        s.command("stat /system/sandbox.absent", TOP, b"stat /system/sandbox.absent refused rc=04")
        s.command("settings sandbox beta", TOP, b"profile=beta keyboard.layout=uk level=system locked=system")
        launch_layout(s, "eid beta", "uk")
        s.command("unset keyboard.layout_locked", TOP, b"keyboard.layout_locked=off")
        launch_layout(s, "eid alpha", "uk")
        launch_layout(s, "eid beta", "us")
        s.command("keyboard layout", TOP, b"keyboard layout=uk")
        s.command("unset sandbox beta keyboard.layout", TOP,
                  b"profile=beta keyboard.layout=uk level=system by=controller")
        launch_layout(s, "eid beta", "uk")
        s.command("settings", TOP, b"storage.interrupts=on level=default")
    _, files = current(disk)
    require("/system/sandbox.absent" not in files, "absent profile exists after cold boot")
    with disk.open("rb") as stream:
        for i, (path, expected) in enumerate((
            ("/system/sandbox.alpha", b"keyboard.layout=uk\n"),
            # Lines this build does not load in a profile (an unknown key,
            # keys a profile may not set here) never take effect, but a
            # rewrite keeps them for a newer build.
            (beta, b"future.key=7\nstorage.interrupts=off\nkeyboard.layout_locked=on\n"),
            (broken, b"not a settings record\n"),
            (gamma, b""),
        )):
            dest = root / f"sandbox-settings-export-{sector}-{i}"
            export(stream, files[path], dest)
            require(dest.read_bytes() == expected, f"unexpected profile bytes: {path}")
    return ("named profiles isolate keyboard layout, inherit and honor a system lock; "
            "controller-only publication survives cold boot")


def settings_unreadable_profile(args: argparse.Namespace, root: Path) -> str:
    """An NVMe read error must not turn a valid store into an empty one."""
    settings_path: str = "/system/settings"
    seeded: bytes = b"future.key=7\nlog.console=warn\n"
    original: bytes = build_image(224, {
        settings_path: seeded, "/work/seed": b"seed",
        "/system/sandbox.alpha": b"keyboard.layout=uk\n",
    })
    disk: Path = root / "settings-unreadable.raw"
    disk.write_bytes(original)
    _, files = current(disk)
    [(logical, count, physical)] = files[settings_path]["extents"]
    require(logical == 0 and count == 1, "settings fixture is not one data block")
    fault: Path = root / "settings-read-error.conf"
    # Mount reads this block once to check zero padding before its
    # durability fence. Fail the settings loader's read, not the mount.
    fault.write_text(
        '[set-state]\nevent = "flush_to_os"\nstate = "1"\nnew_state = "2"\n'
        '[inject-error]\nevent = "read_aio"\nstate = "2"\n'
        f'sector = "{physical * (mkefs.BLOCK // 512)}"\n'
        'errno = "5"\nonce = "on"\n'
    )
    failed: bytes = b"EIDOLON_SETTINGS defaults reason=unreadable rc=01"
    with vm(args, root, disk, "settings-unreadable", injection=fault) as s:
        require(failed in boot_text(s), "settings boot did not see the injected error")
        s.command("settings", TOP, b"log.console=info level=default")
        s.command(
            "set keyboard.layout uk", TOP,
            b"EIDOLON_SETTING_REFUSED keyboard.layout settings-unreadable rc=01",
        )
        s.command(
            "unset log.console", TOP,
            b"EIDOLON_SETTING_REFUSED log.console settings-unreadable rc=01",
        )
        s.command("keyboard layout", TOP, b"keyboard layout=us")
        s.command("set sandbox alpha keyboard.layout us", TOP,
                  b"profile=alpha system-settings-unreadable")
        s.command("eid alpha", LUAU)
        s.command('print("SBOX_LAYOUT", keyboard.layout())', LUAU, b"SBOX_LAYOUT\tus")
        s.command(":quit", TOP)
    require(disk.read_bytes() == original, "refused settings changes altered the disk")
    with vm(args, root, disk, "settings-readable-again") as s:
        require(
            b"EIDOLON_SETTINGS system=1 ignored=1" in boot_text(s),
            "settings did not reload after a new mount",
        )
        s.command("settings", TOP, b"log.console=warn level=system")
        s.command("set keyboard.layout uk", TOP, b"EIDOLON_SETTING keyboard.layout=uk")
    _, files = current(disk)
    stored: Path = root / "settings-recovered.txt"
    with disk.open("rb") as stream:
        export(stream, files[settings_path], stored)
    require(
        stored.read_bytes() == b"keyboard.layout=uk\nlog.console=warn\nfuture.key=7\n",
        "recovered update dropped existing settings",
    )
    disk.write_bytes(original)
    with vm(args, root, disk, "settings-explicit-reset", injection=fault) as s:
        require(failed in boot_text(s), "settings reset fixture did not see a read error")
        write_draft(s)
        s.command(
            "settings reset", TOP, b"EIDOLON_SETTINGS_RESET_REFUSED worker-draft-pending"
        )
        s.command("discard", TOP, b"draft discarded")
        s.command("settings reset", TOP, b"EIDOLON_SETTINGS_RESET defaults published")
        s.command("set keyboard.layout uk", TOP, b"EIDOLON_SETTING keyboard.layout=uk")
    _, files = current(disk)
    reset_store: Path = root / "settings-reset.txt"
    with disk.open("rb") as stream:
        export(stream, files[settings_path], reset_store)
    require(reset_store.read_bytes() == b"keyboard.layout=uk\n", "explicit reset did not persist")
    return "failed reads preserve every disk byte until reload or explicit reset"


def crash_profile(args: argparse.Namespace, root: Path, sector: int) -> str:
    """A kernel fault writes a dump to the reserved area with the device
    directly; the next boot imports it into /system/crash and clears it."""
    disk: Path = root / f"crash-{sector}.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}, crash=True))
    with vm(args, root, disk, f"crash-{sector}", sector=sector) as s:
        area: dict[str, str] = fields(
            line_starting(boot_text(s), "EIDOLON_CRASH area=")
        )
        require(area["blocks"] == "16" and area["state"] == "ready", f"area {area}")
        boot_id: str = fields(line_starting(boot_text(s), "EIDOLON_LOG ring"))["boot"]
        s.command("time", TOP)
        s.vm.stdin.write(b"crash test\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        dump: bytes = s.wait(b"\r\nEIDOLON_CRASH rebooting\r\n")
        require(
            f"EIDOLON_CRASH boot={boot_id} vector=0000000000000006".encode() in dump
            and b"EIDOLON_CRASH_SAVED bytes=" in dump,
            f"dump {dump[-600:]!r}",
        )
        start: int = s.offset
        s.wait(b"EIDOLON_GUEST_READY")
        s.wait(TOP)
        again: bytes = bytes(s.log[start : s.offset])
        found: dict[str, str] = fields(line_starting(again, "EIDOLON_CRASH_FOUND"))
        require(
            found["state"] == "imported"
            and found["boot"] == boot_id
            and found["path"] == f"/system/crash/{boot_id}",
            f"import {found}",
        )
        require(b"EIDOLON_CRASH area=" in again and b"state=ready" in again, "re-armed")
        s.command("echo off", TOP)
        s.command("crash", TOP, b"state=ready")
    generation, files = current(disk)
    out: Path = root / f"crash-{sector}.txt"
    with disk.open("rb") as stream:
        export(stream, files[f"/system/crash/{boot_id}"], out)
        report: dict[str, Any] = evaluate(stream)
    text: str = out.read_text()
    require(
        text.startswith(f"EIDOLON_CRASH boot={boot_id} vector=0000000000000006"),
        text[:200],
    )
    for part in (
        "\nregisters rax=",
        "\nstack rsp=",
        "\nlog\n",
        "command crash test",
        "\nend\n",
    ):
        require(part in text, f"{part!r} missing from the dump")
    require(
        report["crash_area"] is not None and report["crash_area"]["dump"] is None,
        f"area not cleared: {report['crash_area']}",
    )
    return f"{len(text)} bytes saved by the fault path, imported and cleared (generation {generation})"


def crash_enable_profile(args: argparse.Namespace, root: Path) -> str:
    """An existing volume gains the area in place only when it is free."""
    busy: Path = root / "crash-busy.raw"
    # The big file fills the volume to its last block, through the area.
    big: int = 224 - mkefs.minimum_blocks({"/work/seed": 4, "/work/big": 1}) + 1
    busy.write_bytes(
        build_image(224, {"/work/seed": b"seed", "/work/big": bytes(big * 4096)})
    )
    with vm(args, root, busy, "crash-busy") as s:
        require(b"EIDOLON_CRASH area=none" in boot_text(s), "area on a plain volume")
        refused: bytes = s.command("crash enable", TOP)
        require(b"EIDOLON_CRASH_AREA_REFUSED area-in-use" in refused, f"{refused!r}")
    free: Path = root / "crash-free.raw"
    free.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    with vm(args, root, free, "crash-free") as s:
        s.command("crash", TOP, b"crash area=none")
        s.command("crash enable", TOP, b"EIDOLON_CRASH_AREA_ENABLED")
        s.command("crash", TOP, b"blocks=16 state=ready")
    with vm(args, root, free, "crash-free-again") as s:
        require(b"state=ready" in boot_text(s), "area lost after reboot")
    with free.open("rb") as stream:
        report: dict[str, Any] = evaluate(stream)
    require(
        report["selected"] is not None and report["crash_area"]["dump"] is None, "host"
    )
    return "refused while data owns the area; enabled in place on a free volume"


def crash_full_profile(args: argparse.Namespace, root: Path) -> str:
    """A dump that cannot be imported (the volume is full) is kept, not
    erased, and the area holds it rather than taking a new one."""
    disk: Path = root / "crash-full.raw"
    disk.write_bytes(build_image(224, {"/work/big": bytes(178 * 4096)}, crash=True))
    with vm(args, root, disk, "crash-full") as s:
        boot_id: str = fields(line_starting(boot_text(s), "EIDOLON_LOG ring"))["boot"]
        s.vm.stdin.write(b"crash test\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        s.wait(b"EIDOLON_CRASH_SAVED")
        start: int = s.offset
        s.wait(b"EIDOLON_GUEST_READY")
        s.wait(TOP)
        again: bytes = bytes(s.log[start : s.offset])
        found: str = line_starting(again, "EIDOLON_CRASH_FOUND")
        require(
            fields(found)["state"] == "import-refused"
            and fields(found)["boot"] == boot_id
            and fields(found)["kept"] == "yes"
            and "path" not in fields(found),
            found,
        )
        require(b"state=holding-dump" in again, f"area {again[-300:]!r}")
        s.vm.stdin.write(b"crash test\r")  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        refusal: bytes = s.wait(b"\r\nEIDOLON_CRASH rebooting\r\n")
        not_saved = refusal.find(b"EIDOLON_CRASH_NOT_SAVED reason=holding-previous-dump")
        summary = refusal.find(b"\nframes total=")
        require(0 <= not_saved < summary, f"refused dump output {refusal[-600:]!r}")
    with disk.open("rb") as stream:
        report: dict[str, Any] = evaluate(stream)
    dump: dict[str, Any] = report["crash_area"]["dump"]
    require(
        dump is not None and dump["valid"] and dump["boot"] == boot_id,
        f"dump erased: {report['crash_area']}",
    )
    _, files = current(disk)
    require(not any(p.startswith("/system/crash") for p in files), "imported anyway")
    return "refused import kept the dump; the next crash reported refusal and frame ownership"


def storage_run(
    args: argparse.Namespace, root: Path, sector: int, interrupts: str
) -> tuple[dict[str, str], int, dict[str, bytes]]:
    """The same workload with NVMe completions by interrupt or by polling."""
    disk: Path = root / f"storage-{interrupts}-{sector}.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    name: str = f"storage-{interrupts}-{sector}"
    with vm(args, root, disk, name, sector=sector) as s:
        s.command(f"set storage.interrupts {interrupts}", TOP, b"EIDOLON_SETTING ")
        before: dict[str, str] = fields(
            line_starting(s.command("storage", TOP), "storage ")
        )
        for i in range(6):
            s.command("eid", LUAU)
            out: bytes = s.command(
                "print(pcall(function() fs.begin(); "
                f'fs.write("f{i}","{i}"..string.rep("x",{300 * (i + 1)})); '
                "fs.seal() end))",
                LUAU,
            )
            require(b"true" in out, f"workload write {i}: {out!r}")
            s.command(":quit", TOP)
            s.command("commit", TOP, b"PUBLISHED")
        stats: dict[str, str] = fields(
            line_starting(s.command("storage", TOP), "storage ")
        )
        # The workload's own counts: the setting's own publication is not.
        for key in (
            "irq_waits",
            "irq_completions",
            "polled_completions",
            "nvme_wakes",
            "nvme_interrupts",
        ):
            stats[key] = str(int(stats[key]) - int(before[key]))
    generation, files = current(disk)
    contents: dict[str, bytes] = {}
    with disk.open("rb") as stream:
        for path, row in sorted(files.items()):
            if path.startswith("/work/f"):
                out_path: Path = root / f"{name}{path.replace('/', '_')}"
                export(stream, row, out_path)
                contents[path] = out_path.read_bytes()
    return stats, generation, contents


def storage_profile(args: argparse.Namespace, root: Path, sector: int) -> str:
    on, gen_on, files_on = storage_run(args, root, sector, "on")
    off, gen_off, files_off = storage_run(args, root, sector, "off")
    require(on["completions"] == "msix" and on["msix"] == "yes", f"on {on}")
    require(
        int(on["irq_waits"]) > 0 and int(on["nvme_wakes"]) > 0, f"no interrupts: {on}"
    )
    require(off["completions"] == "polled" and off["irq_waits"] == "0", f"off {off}")
    # Off means the controller sends nothing, not just that nobody sleeps.
    require(off["nvme_interrupts"] == "0", f"MSI-X still signalled when off: {off}")
    require(int(on["nvme_interrupts"]) > 0, f"no MSI-X signals when on: {on}")
    require(gen_on == gen_off and len(files_on) == 6, f"generations {gen_on} {gen_off}")
    require(files_on == files_off, "interrupt and polled runs wrote different bytes")
    return (
        f"{on['irq_waits']} interrupt waits and {on['nvme_wakes']} MSI-X wakes vs polled; "
        f"same {len(files_on)} files and generation {gen_on}"
    )


def nvme_crash_profile(
    args: argparse.Namespace, root: Path, sector: int, mode: str
) -> str:
    """A fault inside the NVMe driver, with a filesystem command in flight
    (and, for nvme-reset, the controller disabled), still leaves a dump."""
    disk: Path = root / f"crash-{mode}-{sector}.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}, crash=True))
    with vm(args, root, disk, f"crash-{mode}-{sector}", sector=sector) as s:
        require(b"path=nvme-queue2" in boot_text(s), "crash queue not in use")
        memory: bytes = s.command("memory", TOP)
        require(
            b"frames total=" in memory and b" nvme owned=5" in memory,
            f"memory {memory!r}",
        )
        boot_id: str = fields(line_starting(boot_text(s), "EIDOLON_LOG ring"))["boot"]
        s.vm.stdin.write(f"crash test {mode}\r".encode())  # type: ignore[attr-defined]
        s.vm.stdin.flush()  # type: ignore[attr-defined]
        dump: bytes = s.wait(b"\r\nEIDOLON_CRASH rebooting\r\n")
        require(b"EIDOLON_CRASH_SAVED bytes=" in dump, f"not saved: {dump[-400:]!r}")
        resets: bytes = (
            b"controller_resets=1" if mode == "nvme-reset" else b"controller_resets=0"
        )
        require(resets in dump, f"expected {resets!r}: {dump[-200:]!r}")
        require(
            0 <= dump.find(b"EIDOLON_CRASH_SAVED bytes=") < dump.find(b"\nframes total=")
            and b" nvme owned=5" in dump,
            "expected save status before the frame summary on serial",
        )
        start: int = s.offset
        s.wait(b"EIDOLON_GUEST_READY")
        s.wait(TOP)
        again: bytes = bytes(s.log[start : s.offset])
        require(
            b"EIDOLON_CRASH_FOUND state=imported boot=" + boot_id.encode() in again,
            f"import {again[-600:]!r}",
        )
    _, files = current(disk)
    out: Path = root / f"crash-{mode}-{sector}.txt"
    with disk.open("rb") as stream:
        export(stream, files[f"/system/crash/{boot_id}"], out)
    text: str = out.read_text()
    for part in (
        "vector=0000000000000006",
        "command crash test",
    ):
        require(part in text, f"{part!r} missing from the {mode} dump")
    return (
        f"dump saved through queue pair 2 and imported ({len(text)} bytes, "
        "with a post-save frame summary on serial)"
    )


def main() -> None:
    p: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument(
        "--only", choices=("log", "console", "keys", "settings", "sandbox-settings", "crash", "storage")
    )
    args: argparse.Namespace = p.parse_args()
    args.build_dir = args.build_dir.resolve()
    args.selector = "guest-native-source"
    args.memory = 512
    args.cpu = "Haswell"
    with TemporaryDirectory(prefix="eid100-") as tmp:
        root: Path = Path(tmp)
        if args.only in (None, "log"):
            print(f"Q35 log: {log_profile(args, root)} PASS", flush=True)
        if args.only in (None, "console"):
            print(f"Q35 console: {console_profile(args, root)} PASS", flush=True)
        if args.only in (None, "keys"):
            print(f"Q35 keys: {keys_profile(args, root)} PASS", flush=True)
        if args.only in (None, "settings"):
            print(f"Q35 settings: {settings_profile(args, root)} PASS", flush=True)
            print(
                f"Q35 settings read error: {settings_unreadable_profile(args, root)} PASS",
                flush=True,
            )
        if args.only in (None, "sandbox-settings"):
            for sector in (512, 4096):
                result: str = sandbox_settings_profile(args, root, sector)
                print(f"Q35 sandbox settings {sector}: {result} PASS", flush=True)
        if args.only in (None, "crash"):
            for sector in (512, 4096):
                result: str = crash_profile(args, root, sector)
                print(f"Q35 crash dump {sector}: {result} PASS", flush=True)
            print(
                f"Q35 crash area: {crash_enable_profile(args, root)} PASS", flush=True
            )
            print(
                f"Q35 crash retained: {crash_full_profile(args, root)} PASS", flush=True
            )
            for mode in ("nvme", "nvme-reset"):
                for sector in (512, 4096):
                    result = nvme_crash_profile(args, root, sector, mode)
                    print(f"Q35 crash {mode} {sector}: {result} PASS", flush=True)
        if args.only in (None, "storage"):
            for sector in (512, 4096):
                result = storage_profile(args, root, sector)
                print(f"Q35 storage interrupts {sector}: {result} PASS", flush=True)


if __name__ == "__main__":
    main()
