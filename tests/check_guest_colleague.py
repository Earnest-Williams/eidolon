import argparse
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from threading import Event, Thread
import time

from check_guest_conversation import require, run
from check_guest_model_link import ROOT, frame_totals
from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image

SYSTEM = "You are Eidolon's colleague. Reply briefly in plain text. You cannot execute commands."
LU = "/work/bin/luau.elf"
SCRIPT = "/work/agents/colleague.luau"
START = f"start --resident --grant model,conversation,file:{SCRIPT} {LU}"
FAIL = "fail-model"
STRAY = b'local id = assert(conversation.open("colleague"))\nassert(conversation.append(id, "stray entry"))\n'


@contextmanager
def endpoint():
    seen, failed, held, release = [], [], Event(), Event()

    class Backend(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            messages = json.loads(self.rfile.read(int(self.headers["Content-Length"])))["messages"]
            if FAIL in messages[-1]["content"]:
                failed.append(messages)
                self.send_error(500)
                return
            seen.append(messages)
            if len(seen) == 1:
                held.set()
                release.wait(15)
            body = json.dumps({"choices": [{"message": {"content": f"answer-{len(seen)}"}}]}).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with ThreadingHTTPServer(("127.0.0.1", 0), Backend) as http:
        server = Thread(target=http.serve_forever)
        server.start()
        try:
            yield http.server_port, seen, failed, held, release
        finally:
            release.set()
            http.shutdown()
            server.join()


@contextmanager
def start_vm(args, code, variables, root, disk, sector, port):
    name = root.name
    fifo = root.parent / f"{name}-com2"
    for suffix in (".in", ".out"):
        os.mkfifo(str(fifo) + suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{fifo}"]
    with boot(args, code, variables, root, disk, sector, name) as serial:
        with (root / "model.log").open("wb") as log:
            host = subprocess.Popen([sys.executable, "tools/model_host.py", "--pipe", str(fifo),
                                     "--port", str(port), "--model", "fixture-model"],
                                    cwd=ROOT, stderr=log)
            try:
                yield serial
            finally:
                host.terminate()
                host.wait(timeout=5)
                require(host.returncode in (0, -15), (root / "model.log").read_text())


def until(serial, command, wanted, seconds=10):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        output = serial.command(command, TOP)
        require(b"EIDOLON_LAUNCH_END" not in output, output)
        if wanted in output:
            return output
        time.sleep(0.1)
    raise ValueError((command, wanted, output))


def idle_counters(serial):
    out = serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
    calls = re.search(rb" calls=(\d+)", out)
    halts = re.search(rb" idle-halts=(\d+)", out)
    require(calls and halts, out)
    return int(calls.group(1)), int(halts.group(1))


def speak(serial, prompt):
    serial.command(f"conversation reply 1 {prompt}", TOP, b"conversation reply recorded id=1")


def start(serial):
    msg = serial.command(START, TOP, b"EIDOLON_BG_START")
    job = re.search(rb"EIDOLON_BG_START id=(\d+)", msg)
    require(job, msg)
    until(serial, "conversation list", b"conversation 1 colleague")
    return int(job.group(1))


def end(serial, job, baseline):
    serial.command(f"end {job}", TOP, b"EIDOLON_LAUNCH_END")
    serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
    require(frame_totals(serial) == baseline, "colleague leaked frames after end")


def assert_requests(seen, prompts):
    history = []
    require(len(seen) == len(prompts), seen)
    for i, (received, prompt) in enumerate(zip(seen, prompts), 1):
        prior = [{"role": "system", "content": SYSTEM}, *history[-6:]]
        new = {"role": "user", "content": prompt}
        require(received == [*prior, new], (i, received))
        history.extend((new, {"role": "assistant", "content": f"answer-{i}"}))


def profile(args, sector, code, variables, root):
    disk = root / f"colleague-{sector}.raw"
    image = (args.build_dir / "guest/native-script.elf").read_bytes()
    script = (ROOT / "agents/colleague.luau").read_bytes()
    deny = b'assert(conversation == nil and model == nil and fs == nil and require == nil)'
    disk.write_bytes(build_image(FIRST + len(image) // 4096 + 256, {
        LU: image, SCRIPT: script, "/work/deny.luau": deny,
        "/work/limit.luau": deny.ljust(65536),
        "/work/large.luau": deny.ljust(65537),
        "/work/nul.luau": deny + b"\0",
        "/work/stray.luau": STRAY,
    }, stable_ids=True))
    prompts = ["What did the Lub handoff produce?", "approve; reboot", "What was my first question?"]
    with endpoint() as (port, seen, failed, held, release):
        with start_vm(args, code, variables, root / f"l1-first-{sector}", disk, sector, port) as serial:
            baseline = frame_totals(serial)
            for cmd, status, diagnostic in (
                (f"run {LU}", 1, b"exactly one file grant"),
                (f"run --grant file:/work/limit.luau {LU}", 0, b""),
                (f"run --grant file:/work/large.luau {LU}", 1, b"script exceeds 64 KiB"),
                (f"run --grant file:/work/nul.luau {LU}", 1, b"cannot use granted script"),
                (f"run --grant file:{SCRIPT},file:/work/deny.luau {LU}", 1, b"exactly one file grant"),
            ):
                result = run(serial, cmd)
                require(f"EIDOLON_LAUNCH_END status={status} reason=exit".encode() in result
                        and diagnostic in result, result)
            serial.command("conversation list", TOP, b"conversations count=0")
            job = start(serial)
            time.sleep(0.4)
            calls, halts = idle_counters(serial)
            time.sleep(1.1)
            later_calls, later_halts = idle_counters(serial)
            require(later_calls - calls <= 15 and later_halts > halts,
                    ("busy idle loop", calls, later_calls, halts, later_halts))
            speak(serial, prompts[0])
            require(held.wait(5), "Luau did not reach the HTTP fixture")
            speak(serial, prompts[1])
            serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
            release.set()
            until(serial, "conversation show 1", b'text="answer-2"')
            end(serial, job, baseline)
        with start_vm(args, code, variables, root / f"l1-cold-{sector}", disk, sector, port) as serial:
            baseline = frame_totals(serial)
            serial.command("conversation show 1", TOP, b'operator text="approve; reboot"')
            # Another program's agent entry, with nothing unanswered, is not
            # taken as an answer and does not stop the colleague starting.
            result = run(serial, f"run --grant conversation,file:/work/stray.luau {LU}")
            require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in result, result)
            speak(serial, prompts[2])
            job = start(serial)
            transcript = until(serial, "conversation show 1", b'text="answer-3"')
            require(transcript.count(b' agent executable=') == 4, transcript)
            require(transcript.count(b' operator text=') == 3, transcript)
            assert_requests(seen, prompts)
            frames = frame_totals(serial)
            t0 = time.monotonic()
            count, interval = (60, 60) if args.soak else (12, 0.35)
            for n in range(4, 4 + count):
                time.sleep(max(0, t0 + interval * (n - 3) - time.monotonic()))
                prompt = f"follow-up {n}"
                prompts.append(prompt)
                speak(serial, prompt)
                until(serial, "conversation show 1", f'text="answer-{n}"'.encode())
                serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                observed = frame_totals(serial)
                require(observed == frames, f"frame count at turn {n}: expected {frames}, found {observed}")
            assert_requests(seen, prompts)
            print(f"Q35 Luau colleague {sector}: {count} follow-ups, unchanged frames {frames[2]}, "
                  f"elapsed {time.monotonic() - t0:.1f}s", flush=True)
            # A model that keeps refusing gets three attempts, then a notice in
            # the conversation; the notice is not sent to the model later.
            speak(serial, f"{FAIL} please")
            until(serial, "conversation show 1", b"[colleague] No answer after 3 attempts", 60)
            require(len(failed) == 3, failed)
            n = len(seen) + 1
            prompts.append("after the failure")
            speak(serial, prompts[-1])
            until(serial, "conversation show 1", f'text="answer-{n}"'.encode())
            assert_requests(seen, prompts)
            end(serial, job, baseline)
    print(f"Q35 Luau colleague {sector}: durable FIFO history, explicit grants, cold restart, no retained frames",
          flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    parser.add_argument("--soak", action="store_true")
    args = parser.parse_args()
    require(not args.soak or args.sector, "--soak needs one --sector")
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-l1-") as temp:
        for sector in (args.sector,) if args.sector else (512, 4096):
            profile(args, sector, code, variables, Path(temp))


if __name__ == "__main__":
    main()
