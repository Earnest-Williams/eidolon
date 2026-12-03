#!/usr/bin/env python3
"""Validate the real EFI and PCI discovery paths under QEMU/OVMF."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from build_plan import BASE, BLOCK, PREFIX, decode


OK = rb"^EIDOLON_KERNEL_OK post-exit-boot-services attempts=([0-9a-f]{16}) descriptors=([0-9a-f]{16}) conventional_pages=([0-9a-f]{16})\r?\n"
REJECT = rb"^EIDOLON_BOOT_FAIL status=8000000000000002 attempts=0000000000000004\r?\n"
DONE = rb"^EIDOLON_PCI_DONE functions=([0-9a-f]{4}) selected=([0-9a-f]{4})\r?\n"
FUNCTION = rb"^EIDOLON_PCI_FUNCTION bdf=([0-9a-f:.]+) vendor=([0-9a-f]{4}) device=([0-9a-f]{4}) revision=[0-9a-f]{2} class=[0-9a-f]{4}\r?\n"
SELECTED = rb"^EIDOLON_CELL_SELECTED bdf=([0-9a-f:.]+) cell=([a-z0-9-]+) caps=([0-9a-f]{2})\r?\n"
NONE = rb"^EIDOLON_CELL_NONE\r?\n"
CELL = b"virtio-blk-pci-modern-probe-v1"

# name, EFI binary, expected target BDF, and whether a same-vendor decoy exists.
CASES = (
    ("boot", "boot", b"00:03.0", False),
    ("retry", "retry", b"00:03.0", False),
    ("reject", "reject", None, False),
    ("slot03", "boot", b"00:03.0", False),
    ("slot06-decoy", "boot", b"00:06.0", True),
    ("bridge-decoy", "boot", b"01:00.0", True),
    ("no-block-decoy", "boot", None, True),
    ("two-blocks", "boot", (b"00:06.0", b"00:07.0"), False),
    ("legacy-block", "boot", None, False),
)


def firmware():
    code = os.environ.get("OVMF_CODE")
    variables = os.environ.get("OVMF_VARS")
    if code or variables:
        if not (code and variables and Path(code).is_file() and Path(variables).is_file()):
            raise ValueError("Set both OVMF_CODE and OVMF_VARS to files from the same firmware build.")
        return Path(code), Path(variables)

    roots = ("/usr/share/OVMF", "/usr/share/edk2/ovmf", "/usr/share/edk2/x64", "/usr/share/edk2-ovmf/x64")
    pairs = (("OVMF_CODE_4M.fd", "OVMF_VARS_4M.fd"),
             ("OVMF_CODE.fd", "OVMF_VARS.fd"),
             ("OVMF_CODE.4m.fd", "OVMF_VARS.4m.fd"))
    for root in map(Path, roots):
        for a, b in pairs:
            if (root / a).is_file() and (root / b).is_file():
                return root / a, root / b
    raise ValueError("OVMF not found; install the x64 OVMF/edk2 package or set OVMF_CODE and OVMF_VARS.")


def topology(name, probe):
    if name in ("boot", "retry", "reject"):
        return ["-device", "virtio-blk-pci,drive=boot,disable-legacy=on,bootindex=1,bus=pcie.0,addr=0x03"]

    # The boot disk does not participate in cell selection in topology cases.
    args = ["-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1"]
    if name.endswith("-decoy"):
        args += ["-device", "virtio-rng-pci,disable-legacy=on,bus=pcie.0,addr=0x03"]
    if name == "no-block-decoy":
        return args
    args += ["-drive", f"if=none,id=probe,format=raw,readonly=on,file={probe}"]
    slot = "pcie.0,addr=0x03" if name == "slot03" else "pcie.0,addr=0x06"
    if name == "bridge-decoy":
        args += ["-device", "pcie-root-port,id=rp0,bus=pcie.0,addr=0x06,chassis=1,slot=6"]
        slot = "rp0,addr=0x00"
    modern = ("disable-modern=on,disable-legacy=off" if name == "legacy-block" else "disable-legacy=on")
    args += ["-device", f"virtio-blk-pci,drive=probe,{modern},bus={slot}"]
    if name == "two-blocks":
        args += ["-drive", f"if=none,id=second,format=raw,readonly=on,file={probe}",
                 "-device", "virtio-blk-pci,drive=second,disable-legacy=on,bus=pcie.0,addr=0x07"]
    return args


def validate(payload, name, variant, expected, decoy):
    if b"EIDOLON_BLOCK_" in payload:
        raise ValueError("ordinary EFI image started the fixture-only block driver")
    if variant == "reject":
        record = re.search(REJECT, payload, re.MULTILINE)
        if (not record or any(marker in payload for marker in
                              (b"EIDOLON_KERNEL_OK", b"EIDOLON_PCI_", b"EIDOLON_CELL_", PREFIX))):
            raise ValueError("rejected handoff reached the kernel or did not fail as expected")
        return [record.group(0).decode().strip()], None

    handoff = re.search(OK, payload, re.MULTILINE)
    done = re.search(DONE, payload, re.MULTILINE)
    if (not handoff or not done or handoff.end() > done.start() or
            b"EIDOLON_BOOT_FAIL" in payload or b"EIDOLON_HANDOFF_FAIL" in payload):
        raise ValueError("kernel handoff or PCI completion record missing or contradictory")
    attempt, descriptors, pages = (int(field, 16) for field in handoff.groups())
    if attempt != (2 if variant == "retry" else 1) or descriptors == 0 or pages == 0:
        raise ValueError("incorrect handoff attempt or empty transferred memory map")

    inventory = re.findall(FUNCTION, payload, re.MULTILINE)
    selected = re.findall(SELECTED, payload, re.MULTILINE)
    absent = re.findall(NONE, payload, re.MULTILINE)
    target_id = (b"1af4", b"1042")
    target_locations = [bdf for bdf, vendor, device in inventory if (vendor, device) == target_id]
    expected_locations = list(expected) if isinstance(expected, tuple) else [expected] if expected else []
    if name == "legacy-block" and (b"00:06.0", b"1af4", b"1001") not in inventory:
        raise ValueError("legacy-only VirtIO disk was not found in inventory")
    if (not inventory or target_locations != expected_locations or
            (decoy and (b"00:03.0", b"1af4", b"1044") not in inventory)):
        raise ValueError("PCI inventory does not match the expected target and/or decoy")
    if len({bdf for bdf, _, _ in inventory}) != len(inventory):
        raise ValueError("PCI inventory contains duplicate function addresses")
    if (int(done.group(1), 16), int(done.group(2), 16)) != (len(inventory), len(selected)):
        raise ValueError("reported scan counts do not match serial records")
    if not expected_locations:
        if selected or len(absent) != 1:
            raise ValueError("selected a cell without a matching VirtIO block device")
        selection = "no matching cell"
    else:
        if selected != [(bdf, CELL, b"1e") for bdf in expected_locations] or absent:
            raise ValueError("selected wrong location, cell, or probe capabilities")
        selection = f"{', '.join(bdf.decode() for bdf in expected_locations)} -> {CELL.decode()} (caps=1e)"
    wire, plan = decode(payload)
    if not handoff.end() <= payload.index(PREFIX) < done.start():
        raise ValueError("build plan not emitted inside the completed kernel scan")
    if tuple(plan["cells"]) != BASE + ((BLOCK,) if expected_locations else ()):
        raise ValueError("build requirements disagree with hardware bindings")
    records = [handoff.group(0).decode().strip(), selection, done.group(0).decode().strip()]
    if decoy:
        records.append("decoy 00:03.0 = 1af4:1044")
    records.append(f"build plan SHA-256: {hashlib.sha256(wire).hexdigest()} {wire.decode()}")
    return records, wire


def test(args, case, code, var_template, probe, *, extra=(), layout=None):
    name, variant, expected, decoy = case
    with tempfile.TemporaryDirectory(prefix="eidolon-") as d:
        temp = Path(d)
        esp = temp / "esp"
        boot = esp / "EFI" / "BOOT"
        boot.mkdir(parents=True)
        shutil.copyfile(args.build_dir / variant / "BOOTX64.EFI", boot / "BOOTX64.EFI")
        vars_image = temp / "OVMF_VARS.fd"
        shutil.copyfile(var_template, vars_image)
        serial = temp / "serial.txt"
        err = temp / "qemu.stderr"
        # QEMU's ide-hd model requires a writable backing node. VVFAT
        # exposes only this case's private, disposable ESP (not the probe).
        boot_medium = (f"readonly=on,file=fat:{esp}" if name in ("boot", "retry", "reject")
                       else f"file=fat:rw:{esp}")
        qemu = [
            args.qemu, "-machine", args.machine, "-accel", "tcg",
            "-cpu", "qemu64", "-smp", "1", "-m", "512",
            "-nodefaults", "-display", "none", "-monitor", "none", "-nic", "none",
            "-serial", f"file:{serial}",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={vars_image}",
            "-drive", f"if=none,id=boot,format=raw,{boot_medium}",
            *topology(layout or name, probe), *extra,
        ]
        payload = b""
        process = None
        final = REJECT if variant == "reject" else DONE
        try:
            with err.open("wb") as stderr:
                process = subprocess.Popen(qemu, stdin=subprocess.DEVNULL,
                                           stdout=subprocess.DEVNULL, stderr=stderr)
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    if serial.exists():
                        payload = serial.read_bytes()
                    if re.search(final, payload, re.MULTILINE) or process.poll() is not None:
                        break
                    time.sleep(0.05)
        finally:
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            if serial.exists():
                payload = serial.read_bytes()
            log = args.build_dir / "serial" / f"{name}.log"
            log.parent.mkdir(parents=True, exist_ok=True)
            log.write_bytes(payload)
        try:
            records, wire = validate(payload, name, variant, expected, decoy)
        except ValueError as error:
            diagnostics = err.read_text(errors="replace")
            raise RuntimeError(f"{name}: {error}\nQEMU stderr: {diagnostics}\nSerial: {payload[-4000:]!r}") from error
        for record in records:
            print(f"{name}: {record}")
        if wire is not None:
            plans = args.build_dir / "plans"
            plans.mkdir(parents=True, exist_ok=True)
            (plans / f"{name}.json").write_bytes(wire + b"\n")
        return wire


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--timeout", type=float, default=25)
    parser.add_argument("--case", choices=[c[0] for c in CASES], action="append",
                        help="run only this case (can be specified more than once)")
    args = parser.parse_args()
    try:
        code, variables = firmware()
        with tempfile.TemporaryDirectory(prefix="eidolon-fixture-") as d:
            probe = Path(d) / "probe.raw"
            disk = b"EidolonOS read-only PCI inventory fixture\n".ljust(1024 * 1024, b"\0")
            probe.write_bytes(disk)
            print("topology normal EFI SHA-256:",
                  hashlib.sha256((args.build_dir / "boot" / "BOOTX64.EFI").read_bytes()).hexdigest())
            print("topology probe disk SHA-256:", hashlib.sha256(disk).hexdigest())
            recipes = {}
            for case in CASES:
                if not args.case or case[0] in args.case:
                    wire = test(args, case, code, variables, probe)
                    if wire is not None:
                        recipes[case[0]] = wire
            for group in (("boot", "retry", "slot03", "slot06-decoy", "bridge-decoy", "two-blocks"),
                          ("no-block-decoy", "legacy-block")):
                if len({recipes[name] for name in group if name in recipes}) > 1:
                    raise RuntimeError("equivalent build requirements emitted different bytes")
            if "slot03" in recipes and "no-block-decoy" in recipes:
                if recipes["slot03"] == recipes["no-block-decoy"]:
                    raise RuntimeError("optional device did not change build-plan bytes")
                print("composition topology: moved/bridged/duplicate bindings share recipe; absent/legacy share base-only recipe")
            if probe.read_bytes() != disk:
                raise RuntimeError("read-only probe fixture changed")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
