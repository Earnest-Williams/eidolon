#!/usr/bin/env python3
"""Independent guest integration/behavioral oracle for the generated driver."""
import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from check_boot import firmware, OK

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
from device import Device, PAGE
from learner import infer
from train import ScratchPort


CHALLENGES = (0, 0xFFFFFFFF, 0x80764AC2, 0x134BD829, 0xE0AC6183)
PREFIX = b"EIDOLON_DRIVER_LAB_"
FINAL = re.compile(rb"^EIDOLON_DRIVER_LAB_(PASS|TIMEOUT|WRONG_VALUE|NO_DEVICE|BAD_BAR)\r?$", re.M)
RECIPE = re.compile(rb"^EIDOLON_DRIVER_LAB_RECIPE ([0-9a-f]{64})\r?$", re.M)
ECHO = re.compile(rb"^EIDOLON_DRIVER_LAB_ECHO ([0-9a-f]{8})\r?$", re.M)


def require(ok, why):
    if not ok:
        raise RuntimeError(why)


def run(args, code, vars_template, name, seed, device_seed, delay=3, stall=False):
    with tempfile.TemporaryDirectory(prefix="eidlab-") as d:
        temp = Path(d)
        boot = temp / "esp" / "EFI" / "BOOT"
        boot.mkdir(parents=True)
        image = args.build_dir / f"lab{seed}" / "BOOTX64.EFI"
        shutil.copyfile(image, boot / "BOOTX64.EFI")
        variables = temp / "vars.fd"
        shutil.copyfile(vars_template, variables)
        scratch = temp / "scratch.mem"
        serial = temp / "serial.log"
        error = temp / "stderr"
        scratch.write_bytes(bytes(PAGE))
        cmd = [args.qemu, "-machine", args.machine, "-accel", "tcg", "-cpu", "qemu64",
               "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none",
               "-nic", "none", "-serial", f"file:{serial}",
               "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
               "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
               "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{temp / 'esp'}",
               "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1"]
        if device_seed is not None:
            cmd += ["-object", f"memory-backend-file,size={PAGE},share=on,mem-path={scratch},id=scratch",
                    "-device", "ivshmem-plain,memdev=scratch,bus=pcie.0,addr=0x08"]
        payload = b""
        with scratch.open("r+b") as backing, mmap.mmap(backing.fileno(), PAGE) as mem, error.open("wb") as err:
            model = Device(mem, device_seed, delay=delay, stall=stall) if device_seed is not None else None
            process = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=err)
            try:
                until = time.monotonic() + args.timeout
                while time.monotonic() < until and process.poll() is None:
                    if model is not None:
                        model.tick()
                    payload = serial.read_bytes() if serial.exists() else b""
                    if FINAL.search(payload):
                        break
                    time.sleep(0.001)
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                if serial.exists():
                    payload = serial.read_bytes()
                path = args.build_dir / "serial" / f"driver-lab-{name}.log"
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(payload)
                events = model.events if model is not None else []
                path.with_suffix(".events.json").write_text(json.dumps(events) + "\n")
        observed = FINAL.findall(payload)
        expected = b"NO_DEVICE" if model is None else b"TIMEOUT" if stall else b"PASS"
        require(observed == [expected] and re.search(OK, payload, re.M) and b"EIDOLON_BLOCK_" not in payload,
                f"{name}: expected {expected!r}, got {observed!r}\n"
                f"{error.read_text(errors='replace')}\n{payload[-4500:]!r}")
        evidence = json.loads((image.parent / "generated_driver.json").read_text())
        require(evidence["seed"] == seed and evidence["discovery_hypotheses"] >= 1
                and evidence["ack_trials"] >= 2 and evidence["confirmation_trials"] >= 2, "missing training passes")
        digest = hashlib.sha256(json.dumps(evidence["recipe"], sort_keys=True, separators=(",", ":")).encode()).hexdigest()
        require(RECIPE.findall(payload) == ([] if model is None else [digest.encode()]), f"{name}: recipe identity")
        echoes = tuple(int(item, 16) for item in ECHO.findall(payload))
        if expected == b"PASS":
            expected_events = [(phase, word) for word in CHALLENGES for phase in ("start", "complete", "ack")]
            require(echoes == CHALLENGES and events == expected_events, f"{name}: incorrect trace {events!r}")
        elif stall:
            require(not echoes and events == [("start", CHALLENGES[0])], f"{name}: stall was not contained")
        else:
            require(not echoes and not events, f"{name}: absent transport was used")
        print(f"driver-lab-{name}: {expected.decode()} recipe={digest} "
              f"observations={len(events)} PE={hashlib.sha256(image.read_bytes()).hexdigest()}", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--timeout", type=float, default=25)
    args = p.parse_args()
    code, variables = firmware()
    for fault, candidates in (("stall", 0), ("mirror", 2)):
        try:
            infer(ScratchPort(41, **{fault: True}))
        except ValueError as error:
            require(f"refusing synthesis: {candidates} " in str(error), str(error))
        else:
            raise RuntimeError(f"synthesized a driver despite ambiguous or missing evidence: {fault}")
        print(f"driver-lab-refusal-{fault}: {candidates} surviving recipes, no driver emitted")
    for seed in range(64):
        # The verifier, unlike infer(), may compare against ground truth.
        model = Device(bytearray(PAGE), seed)
        recipe, _ = infer(ScratchPort(seed))
        require((recipe.input, recipe.output, recipe.command, recipe.status,
                 recipe.start, recipe.ack, recipe.idle, recipe.ready)
                == (model.input, model.output, model.command, model.status,
                    model.start, model.ack, model.codes[0], model.codes[2]),
                f"incorrect synthetic recipe for layout {seed}")
    print("driver-lab-model-oracle: 64 inferred layouts matched hidden ground truth")
    run(args, code, variables, "layout41", 41, 41, delay=4)
    run(args, code, variables, "layout83", 83, 83, delay=7)
    run(args, code, variables, "stall", 41, 41, stall=True)
    run(args, code, variables, "absent", 41, None)
    print("driver lab: two independent layouts, held-out fixture tests and bounded refusal PASS")


if __name__ == "__main__":
    main()
