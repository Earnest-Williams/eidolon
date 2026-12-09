import argparse
import hashlib
from pathlib import Path
import re
import struct
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot, require
from inspect_efs import evaluate
from mkefs import FIRST, build_image


FIRST_FILE = "/work/allowed/first"
SECOND_FILE = "/work/allowed/second"
OTHER = "/work/allowed/deeper/third"


def write(serial, path, value, *, state, actor="helper", grant=True):
    options = f" --profile {actor}" if actor else ""
    options += " --grant conversation"
    if grant:
        options += f",write:{path}"
    out = serial.command(f"start --resident{options} /work/probe write {value}", TOP)
    require(b"EIDOLON_LAUNCH_REFUSED" not in out, out)
    end = b"L5 " + state.encode() + b"\r\n"
    return out if end in out else out + serial.wait(end)


def read(serial, path, value):
    out = serial.command(f"run --grant file:{path} /work/probe read", TOP)
    require(b"EIDOLON_LAUNCH_REFUSED" not in out, out)
    marker = b"L5 file:" + value.encode() + b"\r\n"
    if marker not in out:
        out += serial.wait(marker)
    return out


def generation(out, prefix):
    found = re.search(prefix + rb" generation=(\d+)", out)
    require(found is not None, out)
    return int(found[1])


def make_disk(args, disk, full=False):
    exe = (args.build_dir/"guest/restore-probe.elf").read_bytes()
    data = {"/work/probe": exe, FIRST_FILE: b"first-old", SECOND_FILE: b"second-old",
            OTHER: b"untouched"}
    if full:
        row = struct.Struct("<QQ16sII")
        zero = bytes(16)
        records = row.pack(1, 0, zero, 0, 9)+b"colleague"
        records += (row.pack(1, 0, zero, 2, 1)+b"x")*255
        data["/system/conversations-v1"] = b"EIDCONV\x01"+hashlib.sha256(records).digest()+records
    disk.write_bytes(build_image(FIRST + 1024, data, stable_ids=True, recycle_pins=True))


def profile(args, code, variables, root, sector):
    disk = root/f"restore-{sector}.raw"
    make_disk(args, disk)
    with boot(args, code, variables, root/f"live-{sector}", disk, sector, f"l5-live-{sector}") as serial:
        serial.command("history", TOP, b"EIDOLON_HISTORY none")
        serial.command("set sandbox helper publish.unasked /system/*", TOP, b"invalid-value")
        serial.command("set sandbox helper publish.unasked /work/allowed/*", TOP, b"EIDOLON_SANDBOX_SETTING")
        serial.command("settings sandbox helper", TOP, b"publish.unasked=/work/allowed/*")
        write(serial, FIRST_FILE, "ignored", state="denied", grant=False)
        g = generation(write(serial, FIRST_FILE, "first-new", state="published"),
                       b"EIDOLON_RESIDENT_PUBLICATION")
        write(serial, SECOND_FILE, "second-new", state="published")
        read(serial, FIRST_FILE, "first-new")
        read(serial, SECOND_FILE, "second-new")
        for i in range(8):
            serial.command(f"conversation reply 1 marker-after-publication-{i}", TOP, b"conversation reply recorded")
        history = serial.command("history", TOP, b"by=resident:helper")
        require(f"generation={g} previous={g-1} by=resident:helper restorable=yes".encode() in history, history)
        notice = serial.command("conversation show 1", TOP, b"publication executable=")
        require(b"Published /work/allowed/first" in notice and b"marker-after-publication" in notice, notice)
        u = generation(serial.command(f"undo {g}", TOP, b"EIDOLON_UNDO"), b"EIDOLON_UNDO")
        require(u>g, u)
        read(serial, FIRST_FILE, "first-old")
        read(serial, SECOND_FILE, "second-old")
        read(serial, OTHER, "untouched")
    with boot(args, code, variables, root/f"cold-{sector}", disk, sector, f"l5-cold-{sector}") as serial:
        serial.command("history", TOP, b"by=controller:undo")
        serial.command("conversation show 1", TOP, b"marker-after-publication")
        read(serial, FIRST_FILE, "first-old")
        read(serial, SECOND_FILE, "second-old")
        serial.command(f"undo {u}", TOP, b"EIDOLON_UNDO generation=")
        read(serial, FIRST_FILE, "first-new")
        read(serial, SECOND_FILE, "second-new")
        write(serial, OTHER, "after-consent", state="pending")
        # One pending slot: a second out-of-policy draft must not replace it.
        write(serial, SECOND_FILE, "second-sneaks", state="refused", actor=None)
        serial.command("history", TOP, b"by=controller:undo")
        serial.command("commit", TOP, b"EIDOLON_GUEST_PUBLISHED")
        read(serial, OTHER, "after-consent")
        read(serial, SECOND_FILE, "second-new")
        started = serial.command("start --resident --profile helper --grant "
                                 f"conversation,write:{FIRST_FILE} /work/probe hold not-approved", TOP)
        if b"L5 ready for revocation" not in started:
            serial.wait(b"L5 ready for revocation\r\n")
        serial.command("unset sandbox helper publish.unasked", TOP, b"publish.unasked=off")
        out = serial.command("conversation reply 1 go-publish", TOP, b"conversation reply recorded")
        if b"L5 pending" not in out:
            serial.wait(b"L5 pending\r\n")
        serial.command("discard", TOP, b"draft discarded")
        read(serial, FIRST_FILE, "first-new")
        serial.command(f"undo {g}", TOP, b"EIDOLON_UNDO refused")
    with disk.open("rb") as source:
        report = evaluate(source)
    require(report.get("selected") and not report.get("pin_quarantine"), report)
    require(any(b.get("publication") for b in report["banks"] if b["valid"]), report)
    full_disk = root/f"full-{sector}.raw"
    make_disk(args, full_disk, full=True)
    with boot(args, code, variables, root/f"full-{sector}", full_disk, sector, f"l5-full-{sector}") as serial:
        serial.command("set sandbox helper publish.unasked /work/allowed/*", TOP, b"EIDOLON_SANDBOX_SETTING")
        before = serial.command("generation", TOP, b"generation ")
        write(serial, FIRST_FILE, "should-not-change", state="refused")
        after = serial.command("generation", TOP, b"generation ")
        require(re.findall(rb"generation ([0-9a-f]+)\r\n", before)[-1] ==
                re.findall(rb"generation ([0-9a-f]+)\r\n", after)[-1], (before, after))
        read(serial, FIRST_FILE, "first-old")
    print(f"Q35 restore {sector}: scoped approval, audited publication, reversible undo, cold history, full-store refusal PASS",
          flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="pc-q35-7.2")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--sector", type=int, choices=(512, 4096))
    args = parser.parse_args()
    args.selector, args.smp, args.cpu = "guest-model-resident", 2, "max"
    code, variables = firmware()
    with tempfile.TemporaryDirectory(prefix="eid-l5-") as temp:
        for sector in (args.sector,) if args.sector else (512, 4096):
            profile(args, code, variables, Path(temp), sector)


if __name__ == "__main__":
    main()
