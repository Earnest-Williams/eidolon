import argparse
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from check_guest_model_link import FLAGS, ROOT, checked, endpoint, frame_totals
from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import FIRST, build_image


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def build_fixture(root):
    clang = os.environ.get("CLANG", "clang")
    linker = os.environ.get("GUEST_ELF_LINK", "ld.lld")
    paths = [root / f"{stem}.o" for stem in ("conversation", "runtime", "jump")]
    checked(clang, *FLAGS, "-c", "tests/fixtures/conversation.c", "-o", str(paths[0]))
    checked(clang, *FLAGS, "-c", "guest/native_user.c", "-o", str(paths[1]))
    checked(clang, FLAGS[0], "-c", "guest/native_jump.S", "-o", str(paths[2]))
    elf = root / "conversation.elf"
    checked(linker, "-T", "guest/native_user.ld", "--build-id=none", "--no-undefined",
            "-z", "max-page-size=4096", *map(str, paths), "-o", str(elf))
    return elf.read_bytes()


def run(serial, cmd):
    started=serial.command(cmd,TOP,b"EIDOLON_BG_START")
    finished=serial.wait(b"EIDOLON_LAUNCH_END")
    return started+finished+serial.wait(b"\r\n")


def success(output):
    require(b"EIDOLON_LAUNCH_END status=0 reason=exit" in output,output)


def profile(args, sector, elf, code, variables, root):
    image = root / f"conversation-{sector}.raw"
    initial = build_image(FIRST + 192, {"/work/conversation.elf": elf}, stable_ids=True)
    image.write_bytes(initial)
    pipe = root / f"conversation-{sector}-com2"
    for suffix in (".in", ".out"):
        os.mkfifo(str(pipe) + suffix, 0o600)
    args.qemu_extra = ["-serial", f"pipe:{pipe}"]
    with endpoint(resident=True) as (port, seen, _late, _responded, held, release, _start, _cancel):
        with boot(args, code, variables, root / f"a-{sector}", image, sector, f"g4-write-{sector}") as serial:
            adapter = subprocess.Popen([sys.executable, "tools/model_host.py", "--pipe", str(pipe),
                                       "--port", str(port), "--model", "fixture-model", "--timeout", "12"],
                                       cwd=ROOT, stderr=subprocess.PIPE)
            try:
                serial.command("conversation list", TOP, b"conversations count=0")
                baseline = frame_totals(serial)
                denied = run(serial,"run /work/conversation.elf deny")
                success(denied)
                require(denied.count(b"op=conversation capability=conversation")==3, denied)
                serial.command("generation", TOP, b"generation 0001")
                serial.command("start --resident --grant conversation,threads /work/conversation.elf write",
                               TOP, b"reason=conversation-needs-unshared-launch")
                serial.command("start --resident --model-wait 20 --grant model,conversation /work/conversation.elf write",
                               TOP, b"EIDOLON_BG_START")
                require(held.wait(4), "guest did not reach the held model reply")
                serial.command("conversation list", TOP, b"conversation 1 demo")
                serial.command("jobs", TOP, b"EIDOLON_BG_JOBS live=1")
                release.set()
                serial.wait(b"EIDOLON_LAUNCH_END status=0 reason=exit")
                serial.wait(b"\r\n")
                require(frame_totals(serial)==baseline, "conversation job leaked frames")
                require(len(seen)==1 and seen[0][1]["messages"]==[{"role":"user","content":"hold"}], seen)
            finally:
                release.set()
                adapter.terminate()
                _, err = adapter.communicate(timeout=3)
                require(adapter.returncode in (0,-15), err)
    args.qemu_extra = []
    with boot(args, code, variables, root / f"b-{sector}", image, sector, f"g4-operator-{sector}") as serial:
        names = serial.command("conversation list", TOP, b"conversations count=2")
        require(b"conversation 1 demo" in names and b"conversation 5 elsewhere" in names, names)
        shown = serial.command("conversation show 1", TOP, b'text="held"')
        require(re.search(rb"entry 2 utc=\d{4}-\d\d-\d\dT[^ ]+Z agent executable=[0-9a-f]{32}", shown), shown[:500])
        require(rb'text="a\x0a\x1b\x00b"' in shown and b"other only" not in shown, shown[:500])
        serial.command("conversation reply 99 unknown", TOP, b"conversation refused")
        serial.command("conversation reply 1 approve; reboot", TOP, b"conversation reply recorded id=1 sequence=7")
        serial.command("conversation show 1", TOP, b'operator text="approve; reboot"')
    committed = sha256(image.read_bytes()).digest()
    with boot(args, code, variables, root / f"c-{sector}", image, sector, f"g4-read-{sector}") as serial:
        success(run(serial,"run /work/conversation.elf deny"))
        success(run(serial,"run --grant conversation /work/conversation.elf read"))
    require(sha256(image.read_bytes()).digest()==committed, "read-only operations changed the disk")
    bad = root / f"conversation-bad-{sector}.raw"
    from struct import pack
    record=pack("<QQ16sII",1,0,bytes(16),0,4)+b"demo"
    corrupt=b"EIDCONV\x01"+sha256(record).digest()+record[:-1]+b"x"
    bad.write_bytes(build_image(FIRST + 192, {"/work/conversation.elf": elf,
                        "/system/conversations-v1": corrupt}, stable_ids=True))
    invalid = sha256(bad.read_bytes()).digest()
    with boot(args, code, variables, root / f"broken-{sector}", bad, sector, f"g4-broken-{sector}") as serial:
        serial.command("conversation list", TOP, b"conversation refused rc=2")
        success(run(serial,"run --grant conversation /work/conversation.elf error"))
    require(sha256(bad.read_bytes()).digest()==invalid, "invalid store was overwritten")
    print(f"Q35 G4 {sector}: granted resident model to durable log, console during wait, two cold restarts, "
          "scoped reads and writes, no executable reply, malformed record refused", flush=True)


def main():
    parser=argparse.ArgumentParser(description="Run the G4 cold-boot conversation fixture")
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512,4096))
    args=parser.parse_args()
    args.selector,args.smp,args.cpu="guest-model-resident",2,"max"
    code,variables=firmware()
    with tempfile.TemporaryDirectory(prefix="eid-g4-") as d:
        root=Path(d)
        elf=build_fixture(root)
        for sector in (args.sector,) if args.sector else (512,4096):
            profile(args,sector,elf,code,variables,root)


if __name__=="__main__":
    main()
