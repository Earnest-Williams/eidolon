#!/usr/bin/env python3
"""Run a manifest of stored programs on Q35 and report their console and receipts."""

import argparse
import importlib.util
from dataclasses import dataclass
from hashlib import file_digest, sha256
import json
import os
from pathlib import Path
import re
import select
import tempfile
import time

from check_boot import firmware
from check_guest_worker import TOP, boot
from mkefs import BLOCK, build_image, minimum_blocks

CASES_PER_IMAGE = 32
FILE_BYTES_LIMIT = 4 * 1024 * 1024
GROUP_BYTES_LIMIT = 32 * 1024 * 1024
IMAGE = "guest-native-launch"
COMPLETE = re.compile(
    rb"(?m)^EIDOLON_LAUNCH_(?P<kind>END|REFUSED) (?P<fields>[^\r\n]+)\r\n"
    rb"(?:EIDOLON_LAUNCH_PIN_LOST [^\r\n]+\r\n)?" + re.escape(TOP)
)
END_FIELDS = re.compile(
    rb"status=(\d+) reason=([a-z-]+)(?: detail=[^\s]+)?"
    rb"(?: maps-denied=(\d+))?(?: throttled=\d+)? generation=([0-9a-f]{4}) receipt=(\d+)"
)
RECEIPT = re.compile(
    rb"(?m)^EIDOLON_LAUNCH_RECEIPT serial=(\d+) status=(\d+) reason=([a-z-]+)"
    rb"(?: maps-denied=(\d+))?(?: throttled=\d+)? generation=([0-9a-f]{4})(?: recording=\d+)?"
    rb"([^\r\n]*)\r\n"
)
WORKER_END = re.compile(
    rb"(?m)^EIDOLON_GUEST_(?:EXIT no sealed draft|REVOKED [^\r\n]+)\r\n"
    rb"(?:EIDOLON_(?:BACKING_RELEASE|(?:IMAGE|STACK|CONTROL)_FRAMES_RELEASE) [^\r\n]+\r\n)*"
    rb"(?:EIDOLON_RECORDING id=[^\r\n]+\r\n)?\Z"
)
RECORDING = re.compile(rb"EIDOLON_RECORDING id=(\d+) receipt=(\d+) entries=(\d+) [^\r\n]* partial=([01]) ")
REPLAY_END = re.compile(rb"EIDOLON_REPLAY_END recording=(\d+) mode=exact entries=(\d+) "
                        rb"result=(matched|diverged|environment)( end=outside)?")


@dataclass(frozen=True)
class Case:
    name: str
    elf: Path
    input: Path
    time_ms: int
    memory_bytes: int


def read_manifest(path):
    rows = json.loads(path.read_text(encoding="utf-8"))
    fields = {"name", "elf", "input", "time_ms", "memory_bytes"}
    if not isinstance(rows, list) or not rows:
        raise ValueError("the manifest must be a nonempty JSON array")
    cases = []
    names = set()
    for i, row in enumerate(rows):
        if not isinstance(row, dict) or set(row) != fields:
            raise ValueError(f"case {i}: expected name, elf, input, time_ms and memory_bytes")
        name, elf, data, ms, memory = (row[k] for k in ("name", "elf", "input", "time_ms", "memory_bytes"))
        if not isinstance(name, str) or not name or name in names:
            raise ValueError(f"case {i}: names must be nonempty and unique")
        if type(ms) is not int or not 1 <= ms <= 60000:
            raise ValueError(f"{name}: time_ms must be an integer from 1 to 60000")
        if type(memory) is not int or not 0 <= memory <= 504 * 1024 * 1024:
            raise ValueError(f"{name}: memory_bytes must be an integer from 0 to 528482304")
        for value in (elf, data):
            if not isinstance(value, str) or not value or not (path.parent / value).is_file():
                raise ValueError(f"{name}: elf and input must name regular files")
        names.add(name)
        cases.append(Case(name, path.parent / elf, path.parent / data, ms, memory))
    return cases


def read_completed(serial, case):
    deadline = time.monotonic() + 25 + case.time_ms / 1000
    start = serial.offset
    while True:
        match = COMPLETE.search(serial.log[start:])
        if match:
            serial.offset = start + match.end()
            return bytes(serial.log[start:start + match.start()]), match.group("kind"), match.group("fields")
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError(f"{case.name}: host timed out waiting for the launch receipt: {serial.log[-1000:]!r}")
        ready, _, _ = select.select([serial.vm.stdout], [], [], min(remaining, 0.25))
        if ready:
            data = os.read(serial.vm.stdout.fileno(), 8192)
            if not data:
                raise RuntimeError(f"{case.name}: QEMU ended without a launch receipt")
            serial.log.extend(data)


def replay_case(serial, case, transcript):
    """The replay gate (R3): the recorded run replays exactly, then its log
    is dropped. A run stopped from outside replays to its last call."""
    recorded = RECORDING.search(transcript)
    if recorded is None or recorded.group(4) != b"0":
        raise RuntimeError(f"{case.name}: no complete recording: {transcript[-1000:]!r}")
    ident = recorded.group(1).decode("ascii")
    serial.vm.stdin.write(f"replay {ident}".encode("ascii") + b"\r")
    serial.vm.stdin.flush()
    replayed, kind, fields = read_completed(serial, Case(case.name, case.elf, case.input, 60000, 0))
    end = REPLAY_END.search(replayed)
    if (kind != b"END" or end is None or end.group(3) != b"matched" or
            end.group(2) != recorded.group(3) or b" replay=1" not in fields):
        raise RuntimeError(f"{case.name}: did not replay exactly: {replayed[-2000:]!r} {fields!r}")
    dropped = serial.command(f"recording drop {ident}", TOP)
    if f"EIDOLON_RECORDING_DROPPED id={ident} ".encode("ascii") not in dropped:
        raise RuntimeError(f"{case.name}: recording drop {ident}: {dropped!r}")
    return end.group(4) is not None


def run_case(serial, case, path, input_path, expected_serial, replay=False, *, current=True):
    record = "--record " if replay else ""
    command = f"run {record}--time {case.time_ms} --memory {case.memory_bytes} --grant file:{input_path} {path}"
    serial.vm.stdin.write(command.encode("ascii") + b"\r")
    serial.vm.stdin.flush()
    transcript, kind, fields = read_completed(serial, case)
    if kind == b"REFUSED":
        raise RuntimeError(f"{case.name}: native launch refused: {fields!r}")
    end = END_FIELDS.fullmatch(fields)
    begin = re.match(
        rb"EIDOLON_LAUNCH_BEGIN path=" + re.escape(path.encode("ascii")) +
        rb" argc=1 pages=\d+ caps=2 generation=([0-9a-f]{4})(?: guard=\w+ guard-starts=\d+)?(?: cpu=\w+)?\r\n"
        rb"(?:EIDOLON_RECORDING_BEGIN [^\r\n]+\r\n)?", transcript
    )
    if end is None or begin is None:
        raise RuntimeError(f"{case.name}: malformed launch transcript: {transcript[-1000:]!r} {fields!r}")
    status, reason, denied, generation, receipt = end.groups()
    if int(receipt) != expected_serial or not 0 <= int(status) <= 255 or generation != begin[1]:
        raise RuntimeError(f"{case.name}: inconsistent launch receipt: {fields!r}")
    listed = RECEIPT.findall(serial.command("launch receipts", TOP))
    # J6 and S3 exercise pinned ABI fixtures. The current kernel must
    # additionally confirm both budgets under factory policy.
    suffix = b""
    if current:
        suffix = (f" policy=1 requested-ms={case.time_ms} admitted-ms={case.time_ms}"
                  f" requested-bytes={case.memory_bytes} admitted-bytes={case.memory_bytes}").encode()
    expected = (receipt, status, reason, denied or b"", generation, suffix)
    if not listed or listed[-1] != expected:
        raise RuntimeError(f"{case.name}: launch receipts did not confirm {fields!r}: {listed!r}")
    console = transcript[begin.end():]
    worker_end = WORKER_END.search(console)
    if worker_end is None:
        raise RuntimeError(f"{case.name}: missing resident termination line: {console[-1000:]!r}")
    if replay:
        replay_case(serial, case, transcript)
    return {
        "name": case.name,
        "console": console[:worker_end.start()].replace(b"\r\n", b"\n").decode("ascii"),
        "status": int(status),
        "reason": reason.decode("ascii"),
        "receipt": int(receipt),
    }


def groups(cases):
    files, launches, used = {}, [], 0
    for case in cases:
        payloads = []
        for source in (case.elf, case.input):
            with source.open("rb") as stream:
                payload = stream.read(FILE_BYTES_LIMIT + 1)
            if len(payload) > FILE_BYTES_LIMIT:
                raise ValueError(f"{case.name}: each ELF and input must be at most 4 MiB")
            payloads.append(payload)
        size = sum((len(data) + BLOCK - 1) // BLOCK for data in payloads) * BLOCK
        if len(launches) == CASES_PER_IMAGE or used + size > GROUP_BYTES_LIMIT:
            yield files, launches, used
            files, launches, used = {}, [], 0
        number = len(launches)
        elf, data = f"/work/{number}.elf", f"/work/{number}.in"
        files[elf], files[data] = payloads
        launches.append((case, elf, data))
        used += size
    if launches:
        yield files, launches, used


def pinned_image(eidolon):
    """Volumes for a kernel built from the Eidolon checkout at eidolon, made
    with that checkout's own mkefs: the volume format follows the kernel."""
    spec = importlib.util.spec_from_file_location("pinned_mkefs", Path(eidolon) / "tools/mkefs.py")
    mkefs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mkefs)

    def image(files):
        data = sum((len(body) + mkefs.BLOCK - 1) // mkefs.BLOCK for body in files.values())
        return mkefs.build_image(max(128, mkefs.FIRST + 2 + data), files, stable_ids=True)
    return image


def current_image(files):
    """A volume in this checkout's format, just large enough for files."""
    blocks = minimum_blocks({name: len(data) for name, data in files.items()})
    return build_image(max(128, blocks), files, stable_ids=True)


def run_batch(args, cases, image_for=current_image):
    """image_for builds the volume; a kernel built from another revision
    needs that revision's image tools."""
    code, variables = firmware()
    results = []
    for image_number, (files, launches, used) in enumerate(groups(cases)):
        with tempfile.TemporaryDirectory(prefix="eidolon-j3-") as directory:
            root = Path(directory)
            disk = root / "state.raw"
            image = image_for(files)
            disk.write_bytes(image)
            original = sha256(image).digest()
            del image, files
            label = f"j3-stored-batch-{args.log_tag}-{args.sector}-{image_number}"
            with boot(args, code, variables, root / "vm", disk, args.sector, label) as serial:
                serial.command("launch receipts", TOP, b"EIDOLON_LAUNCH_RECEIPTS none")
                for number, (case, elf, data) in enumerate(launches, 1):
                    results.append(run_case(serial, case, elf, data, number, getattr(args, "replay", False),
                                            current=image_for is current_image))
            with disk.open("rb") as f:
                if file_digest(f, "sha256").digest() != original:
                    raise RuntimeError(f"{label}: read-only runs changed the state image")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--sector", required=True, type=int, choices=(512, 4096))
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--replay", action="store_true",
                        help="record each case and replay it exactly (the R3 gate); needs a kernel with replay")
    args = parser.parse_args()
    args.log_tag = re.sub(r"[^a-zA-Z0-9_-]", "_", args.manifest.stem)[:40]
    args.selector = IMAGE
    args.cpu = "max"
    try:
        cases = read_manifest(args.manifest)
        print(json.dumps(run_batch(args, cases), indent=2))
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
