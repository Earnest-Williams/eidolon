#!/usr/bin/env python3
"""Read actual Q35 pixels after firmware exits, and check the headless fallback."""
import argparse
import json
import os
import re
import select
from pathlib import Path
import shutil
import subprocess
import tempfile
from time import monotonic, sleep

from check_boot import firmware
from check_trial import require

PATTERN = b"EIDOLON_DISPLAY_PATTERN post-EBS"
NONE = b"EIDOLON_DISPLAY_UNAVAILABLE no validated linear GOP"


def wait_for(test, vm, label):
    until = monotonic() + 30
    while monotonic() < until and vm.poll() is None:
        if test():
            return
        sleep(0.05)
    raise RuntimeError(f"did not observe {label}")


def capture(vm, screen):
    # QMP acknowledges screendump only after QEMU has written and closed it.
    # File existence (or even a large partial size) does not prove completion.
    pending = bytearray()
    until = monotonic() + 30

    def receive():
        while b"\n" not in pending:
            left = until - monotonic()
            if left <= 0 or not select.select([vm.stdout], [], [], left)[0]:
                raise RuntimeError("QMP timed out waiting for screenshot completion")
            chunk = os.read(vm.stdout.fileno(), 8192)
            if not chunk:
                raise RuntimeError("QMP closed before screenshot completion")
            pending.extend(chunk)
        line, _, rest = pending.partition(b"\n")
        pending[:] = rest
        return json.loads(line)

    def command(ident, op, **args):
        req = {"execute": op, "id": ident, "arguments": args}
        vm.stdin.write(json.dumps(req).encode() + b"\n")
        vm.stdin.flush()
        while monotonic() < until:
            reply = receive()
            if reply.get("id") == ident:
                require("return" in reply, f"QMP {op}: {reply!r}")
                return
        raise RuntimeError(f"QMP {op} did not acknowledge")

    require("QMP" in receive(), "QMP greeting missing")
    command(1, "qmp_capabilities")
    command(2, "screendump", filename=str(screen))


def check_screen(screen):
    magic, dims, limit, pixels = screen.read_bytes().split(b"\n", 3)
    width, height = map(int, dims.split())
    require(magic == b"P6" and limit == b"255" and min(width, height) > 0 and
            len(pixels) == width * height * 3, "unexpected captured image format")
    def point(x, y):
        off = (y * width + x) * 3
        return pixels[off:off+3].hex()
    for x, y, color in (
        (0, 0, "202430"),
        (16, 16, "353b4d"), (41, 41, "55bbff"), (25, 41, "353b4d"),
        (68, 30, "202430"), (72, 16, "353b4d"), (81, 81, "ffa750"),
        (97, 97, "353b4d"), (174, 174, "353b4d"), (184, 184, "202430"),
    ):
        if x < width and y < height:
            require(point(x, y) == color, f"pixel {(x,y)} is {point(x,y)} not {color}")
    if width > 184 or height > 184:
        require(point(width-1,height-1)=="202430","bottom-right background not drawn")
    return width, height


def profile(args, code, variables, vga):
    label = "vga" if vga else "headless"
    with tempfile.TemporaryDirectory(prefix="eid-display-") as t:
        root = Path(t)
        boot = root/"esp/EFI/BOOT"
        boot.mkdir(parents=True)
        shutil.copyfile(args.build_dir/"display-probe/BOOTX64.EFI",boot/"BOOTX64.EFI")
        var = root/"vars.fd"
        shutil.copyfile(variables,var)
        log = root/"serial"
        screen = root/"screen.ppm"
        cmd = [args.qemu, "-machine", args.machine, "-accel", "tcg", "-m", "256",
               "-nodefaults", "-display", "none", "-nic", "none", "-monitor", "none",
               "-serial", f"file:{log}", "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
               "-drive", f"if=pflash,format=raw,unit=1,file={var}",
               "-drive", f"if=none,id=boot,format=raw,file=fat:rw:{root/'esp'}",
               "-device", "ide-hd,drive=boot,bus=ide.0,bootindex=1"]
        if vga:
            cmd += ["-device", "VGA", "-qmp", "stdio"]
        with (root/"qemu.log").open("wb") as trace, subprocess.Popen(
                cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE if vga else trace, stderr=trace) as vm:
            try:
                wait_for(lambda: log.exists() and b"EIDOLON_PCI_DONE" in log.read_bytes(), vm, label)
                raw = log.read_bytes()
                marker, forbidden = (PATTERN, NONE) if vga else (NONE, PATTERN)
                require(raw.count(marker) == 1 and forbidden not in raw and
                        0 <= raw.find(b"EIDOLON_KERNEL_OK post-exit-boot-services") < raw.index(marker),
                        f"{label}: wrong kernel confirmation {raw[-2500:]!r}")
                if vga:
                    cache=re.search(rb"EIDOLON_DISPLAY_CACHE (UC- PAT \(preserves WC MTRR\)|UC|WC PAT \(subject to MTRR\))\r?\n",raw)
                    phys=re.search(rb"EIDOLON_DISPLAY_PHYSICAL ([0-9a-f]{16})\r?\n",raw)
                    require(cache and phys and max(cache.end(),phys.end()) < raw.index(marker)+1,
                            "explicit framebuffer map evidence missing")
                    capture(vm, screen)
                    w,h=check_screen(screen)
            finally:
                if vm.poll() is None:
                    vm.terminate()
                    try: vm.wait(timeout=4)
                    except subprocess.TimeoutExpired:
                        vm.kill(); vm.wait()
                evidence = args.build_dir/"serial"
                evidence.mkdir(exist_ok=True)
                if log.is_file():
                    shutil.copyfile(log,evidence/f"display-{label}.log")
                shutil.copyfile(root/"qemu.log",evidence/f"display-{label}-qemu.log")
        if vga:
            shutil.copyfile(screen,args.build_dir/"serial/display-vga.ppm")
            print(f"Q35 display: {w}x{h}, physical 0x{phys[1].decode()}, {cache[1].decode()}, independent screenshot pixels confirm post-EBS board PASS",flush=True)
        else:
            print("Q35 display: absent VGA falls back to normal serial/PCI boot PASS",flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    code,variables=firmware()
    profile(args,code,variables,True)
    profile(args,code,variables,False)


if __name__ == "__main__":
    main()
