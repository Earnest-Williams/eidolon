#!/usr/bin/env python3
"""A model reply from before an in-place reboot must not answer the next boot.

The host adapter and its COM2 pipes outlive a guest `reboot` inside one QEMU
session. A resident program asks the model and the backend holds the reply;
the guest reboots and a fresh program asks again; the held reply ("stale")
is released while the fresh request waits. The fresh program must receive
its own reply ("held"); the fixture exits 114 on any other text.
"""

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Event, Lock, Thread

from check_guest_model_link import ROOT, build_fixture, require

sys.path.insert(0, str(ROOT / "tools"))
from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image


class Backend:
    """Holds each "hold" request until released; the first answers "stale"."""

    def __init__(self):
        self.lock = Lock()
        self.calls = 0
        self.arrived = [Event(), Event()]
        self.release = [Event(), Event()]
        self.answered = [Event(), Event()]

    def handler(self):
        backend = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_POST(self):
                self.rfile.read(int(self.headers["Content-Length"]))
                with backend.lock:
                    call = min(backend.calls, 1)
                    backend.calls += 1
                backend.arrived[call].set()
                backend.release[call].wait(30)
                text = "stale" if call == 0 else "held"
                body = json.dumps({"choices": [{"message": {"content": text}}]}).encode()
                try:
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                except (BrokenPipeError, ConnectionResetError):
                    pass  # the adapter abandoned this request
                backend.answered[call].set()

        return Handler

    def finish(self):
        for event in self.release:
            event.set()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    parser.add_argument("--adapter", default="tools/model_host.py")
    args = parser.parse_args()
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-model-reboot-") as temp:
        root = Path(temp)
        elf = build_fixture(root)
        for sector in (args.sector,) if args.sector else (512, 4096):
            run(args, code, variables, root, sector, elf)


def run(args, code, variables, root, sector, elf):
    image = root / f"disk-{sector}.raw"
    image.write_bytes(build_image(FIRST + 192, {"/work/probe.elf": elf}, stable_ids=True))
    channel = root / f"m{sector}"
    for suffix in (".in", ".out"):
        os.mkfifo(str(channel) + suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{channel}"]
    backend = Backend()
    with ThreadingHTTPServer(("127.0.0.1", 0), backend.handler()) as http:
        server = Thread(target=http.serve_forever)
        server.start()
        try:
            with boot(args, code, variables, root / f"boot-{sector}", image, sector,
                      f"model-reboot-{sector}") as serial:
                adapter = subprocess.Popen(
                    [sys.executable, args.adapter, "--pipe", str(channel),
                     "--port", str(http.server_port), "--model", "fixture-model", "--timeout", "30"],
                    cwd=ROOT, stderr=subprocess.PIPE)
                try:
                    command = "start --resident --model-wait 30 --grant model /work/probe.elf hold"
                    serial.command(command, TOP, b"EIDOLON_BG_START")
                    require(backend.arrived[0].wait(10), "first request did not reach the backend")
                    serial.command("reboot", TOP, b"EIDOLON_GUEST_READY")
                    serial.command(command, TOP, b"EIDOLON_BG_START")
                    require(backend.arrived[1].wait(10), "request after the reboot did not reach the backend")
                    backend.release[0].set()
                    require(backend.answered[0].wait(10), "held reply was not released")
                    backend.release[1].set()
                    out = serial.wait(b"EIDOLON_LAUNCH_END ")
                    out += serial.wait(b"\r\n")
                    require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in out,
                            f"the program after the reboot got the wrong reply: {out!r}")
                finally:
                    backend.finish()
                    adapter.terminate()
                    _, err = adapter.communicate(timeout=5)
                    if adapter.returncode not in (0, -15):
                        raise RuntimeError(f"adapter failed: {err!r}")
        finally:
            backend.finish()
            http.shutdown()
            server.join()
    print(f"Q35 {sector}: a model reply from before an in-place reboot does not answer the next boot PASS",
          flush=True)


if __name__ == "__main__":
    main()
