#!/usr/bin/env python3
"""Exercise the granted COM2 model service through Q35 and a local HTTP peer."""

import argparse
from contextlib import contextmanager
from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Event, Thread
import time

from check_guest_stored_batch import FLAGS, ROOT, checked

sys.path.insert(0, str(ROOT / "tools"))
from check_boot import firmware
from check_guest_native_source import frame_totals
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image
from model_host import WIRE_TOKEN_LIMIT, bridge_v2, complete, open_fifo

# Longer than the slow launch's whole time budget and the system's wait.
SLOW_SECONDS = 3


def build_fixture(root):
    clang = os.environ.get("CLANG", "clang")
    linker = os.environ.get("GUEST_ELF_LINK", "ld.lld")
    paths = [root / f"{stem}.o" for stem in ("fixture", "runtime", "jump")]
    checked(clang, *FLAGS, "-c", "tests/fixtures/model_link.c", "-o", str(paths[0]))
    checked(clang, *FLAGS, "-c", "guest/native_user.c", "-o", str(paths[1]))
    checked(clang, FLAGS[0], "-c", "guest/native_jump.S", "-o", str(paths[2]))
    elf = root / "probe.elf"
    checked(linker, "-T", "guest/native_user.ld", "--build-id=none", "--no-undefined",
            "-z", "max-page-size=4096", *map(str, paths), "-o", str(elf))
    return elf.read_bytes()


@contextmanager
def endpoint(resident=False):
    seen, allow_late, responded = [], Event(), Event()
    held, release_held, cancel_started, cancel_release = (Event() for _ in range(4))

    class Backend(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            seen.append((self.path, request))
            prompt = request["messages"][-1]["content"]
            if prompt == "slow-headers":
                try:
                    self.wfile.write(b"HTTP/1.0 200 OK\r\n")
                    time.sleep(0.70)
                    self.wfile.write(b"Content-Type: application/json\r\n")
                    time.sleep(0.70)
                    self.wfile.write(b"Content-Length: 2\r\n\r\n{}")
                except (BrokenPipeError, ConnectionResetError):
                    pass
                return
            if prompt == "refuse":
                self.send_error(503)
                return
            if prompt == "timeout":
                allow_late.wait(8)
            if prompt == "slow":
                time.sleep(SLOW_SECONDS)
            if prompt == "hold":
                held.set()
                release_held.wait(15)
            if prompt == "host-timeout":
                cancel_release.wait(15)
            if prompt == "cancel":
                cancel_started.set()
                cancel_release.wait(15)
            reply = {"m" * 512: "x\0é" + "q" * 1020, "empty": "", "timeout": "stale",
                     "slow": "patient", "recover": "recovered", "hold": "held",
                     "corrupt": "bad-frame", "large": "a~}\0" * 10240,
                     "cancel": "retired", "host-timeout": "too late"}[prompt]
            body = json.dumps({"choices": [{"message": {"content": reply}}]}).encode()
            try:
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                return  # the adapter gave up first
            if prompt == "timeout":
                responded.set()

    with ThreadingHTTPServer(("127.0.0.1", 0), Backend) as http:
        server = Thread(target=http.serve_forever)
        server.start()
        try:
            result = (http.server_port, seen, allow_late, responded)
            yield result + (held, release_held, cancel_started, cancel_release) if resident else result
        finally:
            cancel_release.set()
            release_held.set()
            allow_late.set()
            http.shutdown()
            server.join()


def require(condition, detail):
    if not condition:
        raise RuntimeError(detail)


def host_timeout():
    """The adapter's own limit ends a request the model does not answer."""
    with endpoint() as (port, _, allow_late, _):
        began = time.monotonic()
        try:
            complete(port, "fixture-model", "timeout", timeout=1)
        except OSError:
            pass
        else:
            raise RuntimeError("the adapter waited past its timeout")
        require(time.monotonic() - began < 3, "the adapter's timeout was not honoured")
        began = time.monotonic()
        try:
            complete(port, "fixture-model", "slow-headers", timeout=1)
        except TimeoutError:
            require(time.monotonic() - began < 1.30, "header reads exceeded the overall deadline")
        else:
            raise RuntimeError("the adapter did not time out during header parsing")
        require(complete(port, "fixture-model", "slow", timeout=SLOW_SECONDS + 5) == b"patient",
                "the adapter did not wait for a slow reply")
        allow_late.set()
    print("Host adapter: a one-second limit ends a silent request; a longer one waits PASS", flush=True)


def profile(args, logical, elf, code, variables, root):
    image = root / f"model-{logical}.raw"
    # The system waits two seconds for a model; one launch below asks for more.
    original = build_image(FIRST + 192, {"/work/probe.elf": elf,
                                         "/system/settings": b"model.wait_seconds=2\n"}, stable_ids=True)
    image.write_bytes(original)
    channel = root / f"m{logical}"
    for suffix in (".in", ".out"):
        os.mkfifo(str(channel) + suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{channel}"]
    with endpoint() as (port, seen, allow_late, responded):
        with boot(args, code, variables, root / f"boot-{logical}", image, logical, f"g1-model-{logical}") as serial:
            adapter = subprocess.Popen([sys.executable, "tools/model_host.py",
                                       "--pipe", str(channel), "--port", str(port),
                                       "--model", "fixture-model"], cwd=ROOT, stderr=subprocess.PIPE)
            try:
                denied = serial.command("run /work/probe.elf denied", TOP,
                                        b"EIDOLON_LAUNCH_DENIED op=model capability=model")
                require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in denied, "denial did not return to worker")
                require(not seen, "a launch without the grant reached HTTP")
                serial.command("run --grant model,threads /work/probe.elf granted", TOP,
                               b"EIDOLON_LAUNCH_REFUSED reason=model-needs-unshared-launch")
                serial.command("run --time 12000 --grant model /work/probe.elf granted", TOP,
                               b"EIDOLON_LAUNCH_END status=0 reason=exit")
                serial.command("settings", TOP, b"model.wait_seconds=2 level=system")
                for bad, reason in (("0", b"invalid-option"), ("3601", b"over-budget")):
                    serial.command(f"run --model-wait {bad} --grant model /work/probe.elf granted", TOP,
                                   b"EIDOLON_LAUNCH_REFUSED reason=" + reason)
                # A reply slower than the launch's whole time budget and than
                # the system's wait arrives, because this launch asks for a
                # longer wait and the wait is not charged to the launch.
                serial.command("run --time 1000 --model-wait 60 --grant model /work/probe.elf slow", TOP,
                               b"EIDOLON_LAUNCH_END status=0 reason=exit")
                # The system's two-second wait ends this exchange. The program
                # is told, runs on, and exits by itself.
                serial.command("run --time 1200 --grant model /work/probe.elf timeout", TOP,
                               b"EIDOLON_LAUNCH_END status=104 reason=exit")
                allow_late.set()
                require(responded.wait(3), "late model backend did not reply")
                serial.command("run --time 3000 --grant model /work/probe.elf recover", TOP,
                               b"EIDOLON_LAUNCH_END status=0 reason=exit")
                expected = [
                    ("/v1/chat/completions", {"model": "fixture-model", "max_tokens": WIRE_TOKEN_LIMIT,
                     "stream": False, "messages": [{"role": "user", "content": prompt}]})
                    for prompt in ("refuse", "m" * 512, "empty", "slow", "timeout", "recover")
                ]
                require(seen == expected, f"unexpected HTTP requests: {seen!r}")
            except Exception as exc:
                exc.add_note(f"model HTTP requests: {seen!r}")
                raise
            finally:
                adapter.terminate()
                _, err = adapter.communicate(timeout=3)
                if adapter.returncode not in (0, -15):
                    raise RuntimeError(f"model adapter failed: {err!r}")
    require(sha256(image.read_bytes()).digest() == sha256(original).digest(), "model runs changed storage")
    print(f"Q35 {logical}: model authority, exact reply, refusal, bounded requests, configurable wait "
          f"and stale reply isolation PASS",
          flush=True)


def fixture_bridge(channel, port):
    class CorruptFirstReply:
        def __init__(self, sink):
            self.sink = sink

        def write(self, wire):
            if b"bad-frame" in wire:
                wire = wire.replace(b"bad-frame", b"xad-frame", 1)
            return self.sink.write(wire)

        def flush(self):
            self.sink.flush()

    with (open_fifo(channel + ".out", os.O_RDONLY, "rb") as source,
          open_fifo(channel + ".in", os.O_WRONLY, "wb") as sink):
        bridge_v2(source, CorruptFirstReply(sink), int(port), "fixture-model", timeout=8)


def resident_profile(args, logical, elf, code, variables, root):
    image = root / f"resident-{logical}.raw"
    original = build_image(FIRST + 192, {"/work/probe.elf": elf,
                                         "/system/settings": b"model.wait_seconds=2\n"}, stable_ids=True)
    image.write_bytes(original)
    channel = root / f"r{logical}"
    for suffix in (".in", ".out"):
        os.mkfifo(str(channel) + suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{channel}"]
    args.selector, args.smp = "guest-model-resident", 2
    with endpoint(resident=True) as (port, seen, allow_late, responded, held, release_held, cancel_started, cancel_release):
        with boot(args, code, variables, root / f"resident-{logical}", image, logical, f"k2-resident-{logical}") as serial:
            adapter = subprocess.Popen([sys.executable, __file__, "--fixture-bridge", str(channel), str(port)],
                                       cwd=ROOT, stderr=subprocess.PIPE)

            baseline = frame_totals(serial)

            def start(mode, wait=2):
                out = serial.command(f"start --resident --model-wait {wait} --grant model /work/probe.elf {mode}",
                                     TOP, b"EIDOLON_BG_START")
                match = re.search(rb"EIDOLON_BG_START id=(\d+)", out)
                require(match is not None, repr(out))
                return match[1].decode()

            def ended(status):
                serial.wait(f"EIDOLON_LAUNCH_END status={status} reason=exit".encode())
                serial.wait(b"\r\n")

            try:
                start("timeout")
                ended(104)
                start("hold", 20)
                require(held.wait(4), "second request could not reach a busy adapter")
                allow_late.set()
                require(responded.wait(3), "old backend reply not sent")
                serial.command("generation", TOP, b"generation 0001")
                serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                release_held.set()
                ended(0)
                start("corrupt")
                ended(106)
                start("recover")
                ended(0)
                start("wait-host", 20)
                began = time.monotonic()
                ended(107)
                require(time.monotonic() - began < 17, "guest gave up before the HTTP adapter")
                start("recover")
                ended(0)
                job = start("x-cancel", 20)
                require(cancel_started.wait(3), "cancelled job did not reach the host")
                serial.command(f"end {job}", TOP, b"reason=ended-by-console")
                start("recover")
                ended(0)
                cancel_release.set()
                start("large", 20)
                ended(0)
                require(seen[-1][1]["messages"] == [
                    {"role": "system", "content": "first"},
                    {"role": "user", "content": "second"},
                    {"role": "assistant", "content": "large"},
                ], repr(seen[-1]))
                serial.command("eid", b"luau> ")
                serial.command("print(model == nil)", b"luau> ", b"true\r\n")
                serial.command(":quit", TOP)
                serial.command("eid --grant model", b"luau> ")
                serial.command('print(model.complete({{role="user",content="recover"}}))',
                               b"luau> ", b"recovered\r\n")
                serial.command(":quit", TOP)
                serial.command("eid", b"luau> ")
                serial.command("print(model == nil)", b"luau> ", b"true\r\n")
                serial.command(":quit", TOP)
                require(frame_totals(serial) == baseline, "model jobs leaked frames")
            except Exception as exc:
                exc.add_note(f"resident model HTTP requests: {seen!r}")
                raise
            finally:
                release_held.set()
                allow_late.set()
                adapter.terminate()
                _, err = adapter.communicate(timeout=3)
                if adapter.returncode not in (0, -15):
                    raise RuntimeError(f"fixture adapter failed: {err!r}")
    require(sha256(image.read_bytes()).digest() == sha256(original).digest(), "resident model runs changed storage")
    print(f"Q35 resident model {logical}: console during wait, timeout and cancelled-owner recovery, corrupted reply isolation, "
          "40 KiB exact reply, three roles, and scoped Luau grant PASS", flush=True)


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "--fixture-bridge":
        fixture_bridge(*sys.argv[2:])
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--resident", action="store_true")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.cpu = "guest-model-link", "max"
    host_timeout()
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-g1-") as directory:
        root = Path(directory)
        elf = build_fixture(root)
        for logical in (args.sector,) if args.sector else (512, 4096):
            if args.resident:
                resident_profile(args, logical, elf, code, variables, root)
            else:
                profile(args, logical, elf, code, variables, root)


if __name__ == "__main__":
    main()
