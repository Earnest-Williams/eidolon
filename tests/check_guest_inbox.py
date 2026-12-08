import argparse
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time
import zlib

from check_guest_colleague import (LU, ROOT, SCRIPT, assert_requests, endpoint,
                                   start, until)
from check_guest_conversation import require
from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image
from model_host import INBOX_APPEND, INBOX_LIST, INBOX_MAX, WIRE_CHECK, WIRE_HEADER, encode_frame


def cli(sock, *args, check=True):
    p = subprocess.run([sys.executable, "tools/eidolon_inbox.py", "--socket", str(sock), *args],
                       cwd=ROOT, text=True, capture_output=True, timeout=8)
    if check:
        require(p.returncode == 0, (args, p.stderr))
    return p


def malformed(pipe):
    good = encode_frame(INBOX_LIST, 991, b"")
    bad_crc = good[:-2] + bytes((good[-2] ^ 1,)) + good[-1:]
    raw = WIRE_HEADER.pack(2, INBOX_APPEND, 992, INBOX_MAX+1) + b"x" * (INBOX_MAX+1)
    raw += WIRE_CHECK.pack(zlib.crc32(raw))
    over = b"~" + raw.replace(b"}", b"}]").replace(b"~", b"}^") + b"~"
    with Path(str(pipe)+".in").open("wb", buffering=0) as source:
        source.write(bad_crc + over)


def profile(args, code, variables, root, sector):
    disk = root / f"inbox-{sector}.raw"
    image = (args.build_dir/"guest/native-script.elf").read_bytes()
    script = (ROOT/"agents/colleague.luau").read_bytes()
    disk.write_bytes(build_image(FIRST + len(image)//4096 + 256, {LU: image, SCRIPT: script},
                                 stable_ids=True))
    pipe = root/f"com2-{sector}"
    for suffix in (".in", ".out"):
        os.mkfifo(str(pipe)+suffix, 0o600)
    sock = root/f"inbox-{sector}.sock"
    args.qemu_extra = ["-serial", f"pipe:{pipe}"]
    transcript = root/f"l3-{sector}"
    prompts = ["What did the Lub handoff produce?", "Second }~ question", "Remember the first?"]
    with endpoint() as (port, seen, failed, held, release):
        with boot(args, code, variables, transcript, disk, sector, transcript.name) as serial:
            with (transcript/"adapter.log").open("wb") as log:
                host = subprocess.Popen([sys.executable, "tools/model_host.py", "--pipe", str(pipe),
                                         "--port", str(port), "--model", "fixture-model",
                                         "--inbox-socket", str(sock)], cwd=ROOT, stderr=log)
                try:
                    deadline = time.monotonic() + 5
                    while not sock.exists():
                        require(host.poll() is None and time.monotonic() < deadline,
                                (transcript/"adapter.log").read_text())
                        time.sleep(.03)
                    require(cli(sock, "list").stdout == "", "unexpected initial conversation")
                    job = start(serial)
                    listed = cli(sock, "list").stdout
                    require(listed == '1 "colleague"\n', listed)
                    require(cli(sock, "reply", "1", prompts[0]).stdout == "recorded 2\n", "missing acknowledgement")
                    require(held.wait(5), "HTTP fixture did not hold first turn")
                    malformed(pipe)
                    require(cli(sock, "reply", "1", prompts[1]).stdout == "recorded 3\n",
                            "malformed traffic affected the next request")
                    serial.command("generation", TOP, b"generation ")
                    note = root/f"notice-{sector}"
                    follow = subprocess.Popen([sys.executable, "tools/eidolon_inbox.py", "--socket", str(sock),
                                               "follow", "1", "--after", "3", "--notify", sys.executable, "-c",
                                               "import sys; open(sys.argv[1], 'a').write(sys.stdin.read())", str(note)],
                                              cwd=ROOT, stdout=subprocess.PIPE)
                    try:
                        before = time.monotonic()
                        release.set()
                        ready, _, _ = select.select([follow.stdout], [], [], 2)
                        require(ready and time.monotonic()-before<2, "follow did not print within two seconds")
                        got = json.loads(follow.stdout.readline())
                        require(got["author"] == "agent" and got["text"] == "answer-1", got)
                        deadline = time.monotonic()+2
                        while not note.exists() or not note.stat().st_size:
                            require(time.monotonic()<deadline, "notification did not run")
                            time.sleep(.02)
                        require(json.loads(note.read_text().splitlines()[0])["author"] == "agent", "notification lost entry")
                    finally:
                        follow.terminate()
                        follow.wait(timeout=5)
                    until(serial, "conversation show 1", b'text="answer-2"')
                    require(cli(sock, "reply", "1", prompts[2]).stdout.startswith("recorded "), "reply not recorded")
                    until(serial, "conversation show 1", b'text="answer-3"')
                    assert_requests(seen, prompts)
                    require(not failed, failed)
                    shown = [json.loads(x) for x in cli(sock, "show", "1").stdout.splitlines()]
                    require([x["text"] for x in shown if x["origin"]=="host"] == prompts, shown)
                    require(all(x["author"]=="operator" for x in shown if x["origin"]=="host"), shown)
                    visible = serial.command("conversation show 1", TOP, b"operator host")
                    require(b"answer-3" in visible, visible)
                    serial.command(f"end {job}", TOP, b"ended-by-console")
                    for i in range(34):
                        result = cli(sock, "reply", "1", "x"*2048, check=False)
                        if result.returncode:
                            require("store full" in result.stderr and "recorded" not in result.stdout,
                                    (result.stdout, result.stderr))
                            require(24 < i < 34, f"unexpected exhaustion at {i}")
                            break
                    else:
                        raise RuntimeError("expected the bounded store to refuse another reply")
                    prior = cli(sock, "show", "1").stdout
                    require('answer-1' in prior and 'answer-3' in prior, "refused append lost history")
                finally:
                    host.terminate()
                    host.wait(timeout=5)
    with boot(args, code, variables, root/f"l3-cold-{sector}", disk, sector, f"l3-cold-{sector}") as serial:
        out = serial.command("conversation show 1", TOP, b"operator host")
        require(b"answer-3" in out, "host provenance or history did not survive the cold boot")
    print(f"Q35 inbox {sector}: model FIFO, <2 s follow, private notification, malformed-frame "
          "recovery, durable provenance, full-store refusal PASS", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-l3-") as temp:
        for sector in (args.sector,) if args.sector else (512, 4096):
            profile(args, code, variables, Path(temp), sector)


if __name__ == "__main__":
    main()
