import argparse
import difflib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from check_boot import firmware
from check_guest_worker import TOP, boot, require
from mkefs import FIRST, build_image
from model_host import bridge_v2, open_fifo
from tool_host import CANCEL, FAILED, NOT_OFFERED, OK, REQUEST, RESULT, Job, ToolHost


ROOT = Path(__file__).resolve().parents[1]
LUB = "7e7b376f68527b22e85da66da6e87ab5dcc8ed39"
TEST = "tests/bootstrap/fixed_point.py"


class WireFixture:
    def dispatch(self, kind, request_id, payload, send):
        if kind == CANCEL:
            return
        assert kind == REQUEST
        job = Job.decode(payload)
        if job.profile == "unknown":
            result = bytes((NOT_OFFERED,)) + b"not-offered\n"
        elif job.seconds == 3:
            return
        elif job.patch:
            assert len(job.patch) > 4096
            result = bytes((FAILED,)) + b"exit=23\n"
        elif job.tool == 2:
            result = bytes((OK,)) + b"EIDOLON_KERNEL_OK\nEIDOLON_PCI_DONE\n"
        else:
            result = bytes((OK,)) + b"stage2 and stage3 are byte-identical\n"
        send(RESULT, request_id, result)

    def close(self):
        pass


def patch(before, insert):
    lines = before.splitlines(keepends=True)
    return "".join(difflib.unified_diff(lines, insert.splitlines(keepends=True) + lines,
                                      "a/" + TEST, "b/" + TEST)).encode()


def invoke(serial, tool, pin, profile, status, *, grant=True, data="", seconds=20, marker=None):
    options = f" --grant tool:{tool}" if grant else ""
    if data:
        options += f",file:/work/{data}"
    cmd = f"start --resident{options} /work/tool {tool} {pin} {profile} {seconds}"
    out = serial.command(cmd, TOP)
    require(b"EIDOLON_LAUNCH_REFUSED" not in out, out)
    if not grant:
        joined = out if b"L4 denied" in out else out + serial.wait(b"L4 denied\r\n")
        require(b"capability=tool" in joined, joined)
        return
    if seconds==3:
        out += serial.command("generation", TOP, b"generation ")
        require(b"L4 timeout" not in out, out)
    out += serial.wait(b"L4 done\r\n") if b"L4 done\r\n" not in out else b""
    require(b"L4 submitted" in out and b"L4 " + status.encode() + b"\r\n" in out, out)
    if marker:
        require(marker in out, out)


def profile(args, code, variables, root, sector, config, before):
    checks = (f"import os, socket\nassert not os.path.exists({str(ROOT)!r})\n"
              f"assert not os.path.exists({str(args.lub_repo)!r})\n"
              "assert os.getenv('EIDOLON_HOST_SECRET') is None\n"
              "assert all(name == 'lo' for _, name in socket.if_nameindex())\n")
    broken = patch(before, "#" + "x"*4600 + "\n" + checks + "raise SystemExit(23)\n")
    slow = patch(before, "import time\ntime.sleep(40)\n")
    files = {"/work/tool": (args.build_dir/"guest/tool-probe.elf").read_bytes(),
             "/work/fail": broken, "/work/slow": slow,
             "/system/machines": (json.dumps(ToolHost(config).inventory(), indent=2)+"\n").encode()}
    disk = root/f"disk-{sector}.raw"
    disk.write_bytes(build_image(FIRST+1024, files, stable_ids=True))
    pipe = root/f"com2-{sector}"
    for suffix in (".in", ".out"):
        os.mkfifo(str(pipe)+suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{pipe}"]
    transcript = root/f"l4-{sector}"
    if args.fixture:
        argv = [sys.executable, __file__, "--wire-fixture", str(pipe)]
    else:
        argv = [sys.executable, "tools/model_host.py", "--pipe", str(pipe),
                "--port", "1", "--model", "unused", "--tools", str(config)]
    with boot(args, code, variables, transcript, disk, sector, transcript.name) as serial:
        log = transcript/"adapter.log"
        with log.open("wb") as stderr, subprocess.Popen(argv, cwd=ROOT, stderr=stderr,
                                                                      env={**os.environ, "EIDOLON_HOST_SECRET": "fixture"}) as host:
            try:
                invoke(serial, "lub-test", LUB, "fixed-point", "denied", grant=False)
                invoke(serial, "lub-test", LUB, "unknown", "not-offered")
                invoke(serial, "lub-test", LUB, "fixed-point", "failed",
                       data="fail", marker=b"L4 exit-23")
                invoke(serial, "lub-test", LUB, "fixed-point", "ok",
                       marker=b"L4 fixed-point transcript")
                invoke(serial, "boot", args.eidolon_pin, "q35-seed", "ok",
                       marker=b"L4 serial transcript")
                invoke(serial, "lub-test", LUB, "fixed-point", "timeout", data="slow", seconds=3)
                serial.command("generation", TOP, b"generation ")
                if not args.fixture:
                    end = time.monotonic()+5
                    while not re.search(r"host tool request \d+: timeout", log.read_text()):
                        require(time.monotonic()<end, log.read_text())
                        time.sleep(.02)
            finally:
                host.terminate()
                host.wait(timeout=5)
    flavor = "wire fixture" if args.fixture else "sandboxed Lub fail/pass, QEMU serial, refusal and timeout"
    print(f"Q35 host tools {sector}: {flavor} PASS", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    parser.add_argument("--lub-repo", type=Path)
    parser.add_argument("--eidolon-pin")
    parser.add_argument("--fixture", action="store_true")
    parser.add_argument("--wire-fixture")
    args = parser.parse_args()
    if args.wire_fixture:
        with (open_fifo(args.wire_fixture + ".out", os.O_RDONLY, "rb") as source,
              open_fifo(args.wire_fixture + ".in", os.O_WRONLY, "wb") as sink):
            bridge_v2(source, sink, 1, "unused", tools=WireFixture())
        return
    if args.fixture and not args.eidolon_pin:
        args.eidolon_pin = "1"*40
    if not args.eidolon_pin:
        args.eidolon_pin = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    if not args.build_dir or (not args.fixture and args.lub_repo is None):
        parser.error("supply --build-dir and --lub-repo (unless --fixture)")
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    repo = ROOT if args.fixture else args.lub_repo.resolve()
    before = "print('fixed-point')\n" if args.fixture else subprocess.check_output(
        ["git", "-C", str(repo), "show", f"{LUB}:{TEST}"], text=True)
    with tempfile.TemporaryDirectory(prefix="eid-l4-") as temp:
        root = Path(temp)
        config = root/"host.json"
        config.write_text(json.dumps({"host": "test-linux", "tools": {
            "lub-test": {"repo": str(repo), "pin": LUB, "profiles": ["fixed-point"], "max_seconds": 60},
            "boot": {"repo": str(ROOT), "pin": args.eidolon_pin, "profiles": ["q35-seed"], "max_seconds": 60},
        }}))
        for sector in (args.sector,) if args.sector else (512, 4096):
            profile(args, code, variables, root, sector, config, before)


if __name__ == "__main__":
    main()
