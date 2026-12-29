#!/usr/bin/env python3
"""The Eidolon workbench: a persistent Eidolon volume you can boot, put Lub
programs into, build them with lub1 inside Eidolon, keep the results and
take files out again (docs/workbench.md, W1 and W2).

    python3 tools/workbench.py init --lub ../lub        # once
    python3 tools/workbench.py import hello.lub          # into /work/src/
    python3 tools/workbench.py build /work/src/hello.lub hello
    python3 tools/workbench.py run hello
    python3 tools/workbench.py boot                      # interactive console
    python3 tools/workbench.py ls
    python3 tools/workbench.py export /work/bin/hello.elf hello.elf

State lives in --state (default ~/.eidolon/workbench): the volume
(volume.raw) and workbench.json. Every command but init, ls and export
boots Eidolon once (KVM where /dev/kvm is usable, otherwise TCG), does its
work at the console, and powers off; whatever it reports as published is
on the volume. The volume is backed up (volume.raw.bak) before each boot
that may write it.

The image is guest-workbench: the SMP broker kernel (application
processors, jobs, the eid Luau REPL, staged writes and commit) with the
build handoff (`handoff`, `put`). Export uses tools/inspect_efs.py,
the one host-side EidolonFS reader; this tool writes none of its own.
"""

from __future__ import annotations

import argparse
from hashlib import sha256
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path

import orjson

ROOT: Path = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from check_boot import firmware  # noqa: E402
from check_guest_worker import TOP, Serial, boot, command  # noqa: E402
from inspect_efs import evaluate, export  # noqa: E402
from mkefs import build_image  # noqa: E402

IMAGE: str = os.environ.get("EIDOLON_WORKBENCH_IMAGE", "guest-workbench")
SECTOR: int = 512
VOLUME_BLOCKS: int = 65536  # 256 MiB of 4 KiB blocks
DEFAULT_STATE: Path = Path.home() / ".eidolon" / "workbench"
# Bytes per `put data` line: the console takes at most 255 characters, and
# a byte is two hex digits.
CHUNK: int = 112
README: bytes = b"""Eidolon workbench volume.

/work/lub1.elf      the Lub compiler, built for Eidolon
/work/input         the file a build and its program are granted (empty)
/work/src/          sources imported by `workbench.py import`
/work/bin/          programs kept by `workbench.py build` (NAME.elf and
                    NAME.elf.manifest: the artifact and input digests)

At the console:
  eid, then :edit src/X.lub, w to seal, :commit to publish
  handoff build --compiler /work/lub1.elf /work/src/X.lub /work/input
  handoff keep /work/bin/X.elf
  run --grant file:/work/input /work/bin/X.elf
  put begin /work/PATH SIZE, put data HEX, put end SHA256   (what import uses)
  limits show, limits set KEY VALUE, limits save
  ls /work, stat PATH, help
"""


class Failure(Exception):
    pass


class Refused(Failure):
    def __init__(self, cmd: str, reason: str, out: bytes) -> None:
        self.cmd: str = cmd
        self.reason: str = reason
        self.out: bytes = out
        text: str = program_output(out)
        super().__init__(f"{cmd}: refused ({reason})" + (f"\n{text}" if text else ""))


def config_path(state: Path) -> Path:
    return state / "workbench.json"


def load(state: Path) -> dict[str, str]:
    path: Path = config_path(state)
    if not path.is_file():
        raise Failure(f"no workbench at {state}: run `workbench.py init --lub PATH` first")
    data: dict[str, str] = orjson.loads(path.read_bytes())
    return data


def kvm_usable() -> bool:
    kvm: Path = Path("/dev/kvm")
    return kvm.exists() and os.access(kvm, os.R_OK | os.W_OK)


def checked(cmd: list[str], **kw: object) -> bytes:
    result: subprocess.CompletedProcess[bytes] = subprocess.run(
        cmd, check=False, capture_output=True, timeout=600, **kw  # type: ignore[call-overload]
    )
    if result.returncode:
        tail: str = (result.stdout[-1500:] + result.stderr[-1500:]).decode(errors="replace")
        raise Failure(f"{' '.join(cmd)} failed ({result.returncode}):\n{tail}")
    out: bytes = result.stdout
    return out


def build_compiler(lub: Path, work: Path) -> bytes:
    """lub1 for Eidolon, as the J8 check builds it: a Linux-hosted emitter
    built with the handoff platform unit compiles the compiler's own source
    to an Eidolon ELF."""
    generate: Path = lub / "platform/eidolon/emit_handoff_source.py"
    unit: Path = work / "handoff-platform.lub"
    unit.write_bytes(checked(["python3", str(generate), "--platform-unit"]))
    emitter: Path = work / "emitter"
    checked(
        ["sh", str(lub / "tools/build_lub1.sh"), str(emitter)],
        cwd=lub,
        env={**os.environ, "LUB1_PLATFORM_UNIT": str(unit)},
    )
    source: bytes = checked(["python3", str(generate)])
    elf: bytes = checked([str(emitter)], input=source)
    if not elf.startswith(b"\x7fELF"):
        raise Failure("the emitter did not produce an ELF")
    return elf


def ensure_image(build_dir: Path) -> None:
    target: Path = build_dir / IMAGE / "BOOTX64.EFI"
    checked(["make", "-j", str(os.cpu_count() or 2), f"OUT={build_dir}", str(target)], cwd=ROOT)


def cmd_init(args: argparse.Namespace) -> None:
    state: Path = args.state
    if config_path(state).exists() and not args.force:
        raise Failure(f"{state} already holds a workbench (use --force to replace it)")
    state.mkdir(parents=True, exist_ok=True)
    build_dir: Path = args.build_dir.resolve()
    print(f"building {IMAGE} in {build_dir}", flush=True)
    ensure_image(build_dir)
    lub: Path = args.lub.resolve()
    print(f"building lub1 for Eidolon from {lub}", flush=True)
    with tempfile.TemporaryDirectory(prefix="eidolon-workbench-") as tmp:
        compiler: bytes = build_compiler(lub, Path(tmp))
    files: dict[str, bytes] = {
        "/work/lub1.elf": compiler,
        "/work/input": b"",
        "/work/README": README,
    }
    for src in args.imports:
        path: Path = Path(src)
        files[f"/work/src/{path.name}"] = path.read_bytes()
    volume: Path = state / "volume.raw"
    volume.write_bytes(
        build_image(VOLUME_BLOCKS, files, ["/work/src", "/work/bin"], stable_ids=True)
    )
    head: str = checked(["git", "-C", str(lub), "rev-parse", "HEAD"]).decode().strip()
    config: dict[str, str] = {
        "build_dir": str(build_dir),
        "lub": str(lub),
        "lub_head": head,
        "volume": str(volume),
    }
    config_path(state).write_bytes(orjson.dumps(config, option=orjson.OPT_INDENT_2))
    print(f"workbench ready at {state}: lub1 {len(compiler)} bytes from Lub {head[:12]}")


def namespace(config: dict[str, str], accel: str) -> argparse.Namespace:
    use: str = accel
    if use == "auto":
        use = "kvm" if kvm_usable() else "tcg"
    return argparse.Namespace(
        build_dir=Path(config["build_dir"]),
        selector=IMAGE,
        qemu=os.environ.get("QEMU", "qemu-system-x86_64"),
        machine=os.environ.get("MACHINE", "pc-q35-7.2"),
        accel=use,
        cpu="host" if use == "kvm" else "max",
        smp=1,
        memory=1024,
    )


@contextmanager
def session(args: argparse.Namespace) -> Iterator[Serial]:
    config: dict[str, str] = load(args.state)
    volume: Path = Path(config["volume"])
    shutil.copyfile(volume, str(volume) + ".bak")
    code, variables = firmware()
    ns: argparse.Namespace = namespace(config, args.accel)
    with tempfile.TemporaryDirectory(prefix="eidolon-workbench-") as tmp:
        with boot(ns, code, variables, Path(tmp) / "vm", volume, SECTOR, "workbench") as s:
            yield s


def cmd_import(args: argparse.Namespace) -> None:
    to: str = args.to.rstrip("/")
    if not to.startswith("/work/") and to != "/work":
        raise Failure("--to must be under /work")
    with session(args) as s:
        for src in args.files:
            path: Path = Path(src)
            data: bytes = path.read_bytes()
            target: str = f"{to}/{path.name}"
            s.command(f"put begin {target} {len(data)}", TOP, b"EIDOLON_PUT_READY")
            for off in range(0, len(data), CHUNK):
                s.command(f"put data {data[off:off + CHUNK].hex()}", TOP, b"EIDOLON_PUT_OK")
            out: bytes = s.command(f"put end {sha256(data).hexdigest()}", TOP)
            done = re.search(rb"EIDOLON_PUT_DONE [^\r\n]*", out)
            if done is None:
                raise Failure(f"{target}: {out.decode(errors='replace')[-600:]}")
            print(done.group(0).decode(), flush=True)


LAUNCH_END: re.Pattern[bytes] = re.compile(rb"EIDOLON_LAUNCH_END [^\r\n]*")
REFUSED: re.Pattern[bytes] = re.compile(rb"EIDOLON_HANDOFF_REFUSED reason=([a-z-]+)")


def duration(value: str) -> int:
    match = re.fullmatch(r"([0-9]{1,14})(ms|s|m|h)?", value)
    if match:
        scale = {"ms": 1, "s": 1000, "m": 60000, "h": 3600000}
        ms = int(match[1]) * scale[match[2] or "ms"]
        if 0 < ms <= (2**64 - 1) // 1000000:
            return ms
    raise argparse.ArgumentTypeError("expected a positive duration in ms, s, m or h")


def policy(s: Serial, action: str = "show") -> dict[str, int]:
    cmd = f"limits {action}"
    if len(cmd) > 255 or not re.fullmatch(r"[a-zA-Z0-9. ]+", cmd):
        raise Failure("invalid limits command")
    out = s.command(cmd, TOP)
    found = re.search(rb"EIDOLON_LIMITS (revision=[^\r\n]+)", out)
    if not found:
        raise Failure(out.decode(errors="replace")[-600:])
    return {k.decode(): int(v) for k, v in re.findall(rb"([a-z.]+)=([0-9]+)", found[1])}


def cmd_limits(args: argparse.Namespace) -> None:
    if (args.action == "set") != bool(args.values) or len(args.values) % 2:
        raise Failure("use limits show or limits set KEY VALUE [KEY VALUE ...]")
    with session(args) as s:
        if args.action == "set":
            policy(s, "set " + " ".join(args.values))
        values = policy(s, "save" if args.action == "set" else "show")
        for key, value in values.items():
            print(f"{key}={value}")


def wait_result(s: Serial, markers: tuple[bytes, ...], ms: int) -> bytes:
    """One absolute deadline, even when the console keeps printing."""
    until = time.monotonic() + ms / 1000 + 25
    start = s.offset
    scan = start
    while True:
        if any(s.log.find(marker, scan) >= 0 for marker in markers):
            s.offset = len(s.log)
            return bytes(s.log[start:s.offset])
        scan = max(start, len(s.log) - max(map(len, markers)) + 1)
        left = until - time.monotonic()
        if left <= 0:
            raise Failure(f"serial timeout waiting for {markers!r}: {s.log[-1500:]!r}")
        if select.select([s.vm.stdout], [], [], min(left, 1))[0]:
            data = os.read(s.vm.stdout.fileno(), 8192)
            if not data:
                raise Failure(f"serial ended waiting for {markers!r}: {s.log[-1500:]!r}")
            s.log.extend(data)


def handoff(s: Serial, cmd: str, want: bytes, ms: int = 0) -> bytes:
    s.vm.stdin.write(cmd.encode() + b"\r")
    s.vm.stdin.flush()
    out = wait_result(s, (want, b"EIDOLON_HANDOFF_REFUSED"), ms)
    if TOP not in out[out.rfind(b"EIDOLON_HANDOFF_"):]:
        out += s.wait(TOP)
    refused = REFUSED.search(out)
    if refused or want not in out:
        reason: str = refused.group(1).decode() if refused else "no answer"
        raise Refused(cmd, reason, out)
    return out


def drain(s: Serial, quiet: float) -> bytes:
    """What the console prints until it has been silent for `quiet` s."""
    start: int = s.offset  # bytes already read but not yet consumed count
    while True:
        ready, _, _ = select.select([s.vm.stdout], [], [], quiet)
        if not ready:
            break
        chunk: bytes = os.read(s.vm.stdout.fileno(), 8192)
        if not chunk:
            break
        s.log.extend(chunk)
    tail: bytes = bytes(s.log[start:])
    s.offset = len(s.log)
    return tail


def program_output(out: bytes) -> str:
    """The program's console lines, without the kernel's markers."""
    lines: list[str] = []
    for raw in out.decode(errors="replace").replace("\r", "").split("\n"):
        # A job's output can follow the prompt on the same line (seen under
        # KVM, where the job ends after the console has printed it).
        line: str = raw
        while line.startswith("eidolon> "):
            line = line[len("eidolon> ") :]
        if line.startswith("EIDOLON_") or line.startswith("eidolon>"):
            continue
        if line.strip():
            lines.append(line)
    return "\n".join(lines)


def cmd_build(args: argparse.Namespace) -> None:
    name: str = args.name
    if not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
        raise Failure("NAME: letters, digits, '.', '_' and '-' only")
    target: str = f"/work/bin/{name}.elf"
    with session(args) as s:
        # This boot is private to the build. Do not save an override.
        values = policy(s, f"set compiler.time {args.time}" if args.time else "show")
        try:
            out: bytes = handoff(
                s,
                f"handoff build --compiler /work/lub1.elf {args.source} {args.input}",
                b"EIDOLON_HANDOFF_SEALED",
                values["compiler.time"],
            )
        except Refused as refused:
            raise Failure(located(args, refused)) from None
        text: str = program_output(out)
        if text:
            print(text)
        kept: bytes = handoff(s, f"handoff keep {target}", b"EIDOLON_HANDOFF_KEPT")
        line = re.search(rb"EIDOLON_HANDOFF_KEPT [^\r\n]*", kept)
        assert line is not None
        print(line.group(0).decode())


AT_BYTE: re.Pattern[str] = re.compile(r"at byte (\d+)")


def located(args: argparse.Namespace, refused: Refused) -> str:
    """lub1 reports a byte offset; add the line and column in the source,
    read back from the volume."""
    text: str = program_output(refused.out)
    found = AT_BYTE.search(text)
    message: str = text or f"build refused ({refused.reason})"
    if found is None:
        return message
    volume: Path = Path(load(args.state)["volume"])
    with tempfile.TemporaryDirectory() as tmp:
        copy: Path = Path(tmp) / "source"
        try:
            fd: int = os.open(volume, os.O_RDONLY | os.O_NONBLOCK)
            with os.fdopen(fd, "rb") as f:
                files = selected_files(volume)
                export(f, files[args.source], str(copy))
            source: bytes = copy.read_bytes()
        except (Failure, KeyError, OSError):
            return message
    at: int = min(int(found.group(1)), len(source))
    line: int = source.count(b"\n", 0, at) + 1
    column: int = at - (source.rfind(b"\n", 0, at) + 1) + 1
    start: int = source.rfind(b"\n", 0, at) + 1
    end: int = source.find(b"\n", at)
    shown: str = source[start : end if end >= 0 else len(source)].decode(errors="replace")
    return f"{args.source}:{line}:{column}: {message}\n    {shown}\n    {' ' * (column - 1)}^"


def cmd_run(args: argparse.Namespace) -> None:
    path: str = (
        args.program if args.program.startswith("/work/") else f"/work/bin/{args.program}.elf"
    )
    items: list[str] = [f"file:{g}" for g in args.grant]
    if args.directory:
        items.append(f"dir:{args.directory}")
    if args.output:
        items.append(f"write:{args.output}")
    grants: str = f"--grant {','.join(items)}" if items else ""
    extra: str = " ".join(args.args)
    with session(args) as s:
        maximum = policy(s)["launch.time.maximum"]
        ms = args.time or maximum
        if ms > maximum:
            raise Failure(f"over-budget: requested {ms} ms, maximum {maximum} ms")
        cmd = f"run {grants} --time {ms} {path} {extra}".replace("  ", " ").strip()
        if args.output and args.output not in selected_files(Path(load(args.state)["volume"])):
            # A write grant names an existing file: create it empty first.
            s.command(f"put begin {args.output} 0", TOP, b"EIDOLON_PUT_READY")
            s.command(f"put end {sha256(b'').hexdigest()}", TOP, b"EIDOLON_PUT_DONE")
        s.vm.stdin.write(cmd.encode() + b"\r")
        s.vm.stdin.flush()
        out = wait_result(s, (b"EIDOLON_LAUNCH_END", b"EIDOLON_LAUNCH_REFUSED", b"usage: run "), ms)
        # A job's output can reach the console after its end line (the SMP
        # kernel relays it; seen under KVM): read until the console is
        # quiet for half a second.
        out += drain(s, 0.5)
        text: str = program_output(out)
        if text:
            print(text)
        else:
            tail: str = out.decode(errors="replace")[-2500:]
            print(f"workbench: the program printed nothing; console:\n{tail}", file=sys.stderr)
        end = LAUNCH_END.search(out)
        if end is None:
            raise Failure(f"{cmd}: no end\n{out.decode(errors='replace')[-1500:]}")
        print(end.group(0).decode(), file=sys.stderr)
        if b"reason=exit" not in end.group(0) or (args.output and b"status=0 " not in end.group(0)):
            raise SystemExit(1)
        if args.output:
            # The program's file is a staged draft until it is committed.
            done: bytes = s.command("commit", TOP)
            published = re.search(rb"EIDOLON_GUEST_PUBLISHED[^\r\n]*", done)
            if published is None:
                raise Failure(f"commit {args.output}: {program_output(done) or done[-600:]!r}")
            print(published.group(0).decode(), file=sys.stderr)


def selected_files(volume: Path) -> dict[str, dict[str, object]]:
    fd: int = os.open(volume, os.O_RDONLY | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as f:
        result: dict[str, object] = evaluate(f)
    chosen: object = result["selected"]
    if chosen is None:
        raise Failure(f"no valid committed generation: {result['selection_reason']}")
    banks: list[dict[str, object]] = result["banks"]  # type: ignore[assignment]
    for bank in banks:
        if bank["valid"] and bank["generation"] == chosen:
            files: dict[str, dict[str, object]] = bank["files"]  # type: ignore[assignment]
            return files
    raise Failure("the selected generation is not readable")


def cmd_ls(args: argparse.Namespace) -> None:
    files = selected_files(Path(load(args.state)["volume"]))
    for path in sorted(files):
        entry: dict[str, object] = files[path]
        if entry.get("kind") == "file":
            print(f"{entry.get('size', 0):>10}  {path}")
        else:
            print(f"{'dir':>10}  {path}/")


def cmd_export(args: argparse.Namespace) -> None:
    volume: Path = Path(load(args.state)["volume"])
    fd: int = os.open(volume, os.O_RDONLY | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as f:
        result: dict[str, object] = evaluate(f)
        files = selected_files(volume)
        if args.path not in files:
            raise Failure(f"{args.path} is not in the newest committed generation")
        export(f, files[args.path], str(args.output))
    print(f"exported {args.path} to {args.output} (generation {result['selected']})")


def cmd_boot(args: argparse.Namespace) -> None:
    config: dict[str, str] = load(args.state)
    volume: Path = Path(config["volume"])
    shutil.copyfile(volume, str(volume) + ".bak")
    code, variables = firmware()
    ns: argparse.Namespace = namespace(config, args.accel)
    with tempfile.TemporaryDirectory(prefix="eidolon-workbench-") as tmp:
        cmd: list[str] = command(ns, code, variables, Path(tmp) / "vm", volume, SECTOR)
        # Interactive: the console on this terminal; Ctrl-A X powers off.
        i: int = cmd.index("-serial")
        cmd[i + 1] = "mon:stdio"
        cmd.remove("-monitor")
        cmd.remove("none")
        print(
            f"booting {IMAGE} ({ns.accel}); type `help` at eidolon>, Ctrl-A X to power off",
            flush=True,
        )
        subprocess.run(cmd, check=False)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    p.add_argument("--state", type=Path, default=DEFAULT_STATE)
    p.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    sub = p.add_subparsers(dest="command", required=True)
    i = sub.add_parser("init", help="build the image and lub1, and create the volume")
    i.add_argument("--lub", type=Path, required=True, help="a Lub checkout")
    i.add_argument("--build-dir", type=Path, default=ROOT / "build")
    i.add_argument("--import", dest="imports", nargs="*", default=[], metavar="FILE")
    i.add_argument("--force", action="store_true")
    i.set_defaults(func=cmd_init)
    m = sub.add_parser("import", help="copy files into the volume (default /work/src)")
    m.add_argument("files", nargs="+")
    m.add_argument("--to", default="/work/src")
    m.set_defaults(func=cmd_import)
    b = sub.add_parser("build", help="compile SOURCE with lub1 in Eidolon; keep /work/bin/NAME.elf")
    limits = sub.add_parser("limits", help="show or persist operator limits")
    limits.add_argument("action", choices=["show", "set"], nargs="?", default="show")
    limits.add_argument("values", nargs="*")
    limits.set_defaults(func=cmd_limits)
    b.add_argument("--time", type=duration, help="compiler deadline for this build only")
    b.add_argument("source")
    b.add_argument("name")
    b.add_argument("--input", default="/work/input")
    b.set_defaults(func=cmd_build)
    r = sub.add_parser("run", help="run a kept program (NAME or /work/PATH)")
    r.add_argument("program")
    r.add_argument("args", nargs="*")
    r.add_argument(
        "--grant",
        action="append",
        default=[],
        metavar="/work/FILE",
        help="a file to read (fd 0, 3, 4, 5)",
    )
    r.add_argument("--directory", metavar="/work/DIR", help="list direct children on fd 6")
    r.add_argument("--output", metavar="/work/FILE", help="the file sys_write(1) writes, committed")
    r.add_argument("--time", type=duration, help="ms, s, m or h (default: operator maximum)")
    r.set_defaults(func=cmd_run)
    sub.add_parser("boot", help="the interactive console").set_defaults(func=cmd_boot)
    sub.add_parser("ls", help="files in the newest committed generation").set_defaults(func=cmd_ls)
    e = sub.add_parser("export", help="copy a file out of the volume (via inspect_efs)")
    e.add_argument("path")
    e.add_argument("output", type=Path)
    e.set_defaults(func=cmd_export)
    args = p.parse_args()
    try:
        args.func(args)
    except Failure as error:
        print(f"workbench: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
