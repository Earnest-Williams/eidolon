"""Run the exact FAT-loaded Image through generic OpenSBI -> U-Boot booti."""
from hashlib import sha256
import os
from pathlib import Path
import re
from selectors import DefaultSelector, EVENT_READ
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic


def verify_header(image):
    raw = image.read_bytes()
    textoff, size, flags, version = struct.unpack_from("<QQQI", raw, 8)
    if (textoff, size, flags, version, raw[48:60]) != (
        0x200000, len(raw), 0, 2, b"RISCV\x00\x00\x00RSC\x05"
    ):
        raise ValueError("incorrect U-Boot flat Image header")


def boot(qemu, sbi, uboot, disk, variant):
    cmd = [qemu, "-machine", "virt", "-m", "256M", "-smp", "1",
           "-bios", sbi, "-kernel", uboot, "-display", "none",
           "-monitor", "none", "-serial", "stdio",
           "-drive", f"if=none,file={disk},format=raw,id=bootmedia,readonly=on",
           "-device", "virtio-blk-device,drive=bootmedia"]
    log = bytearray()
    deadline = monotonic() + 30
    skip = sent = False
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            with DefaultSelector() as sel:
                sel.register(proc.stdout, EVENT_READ)
                while (remaining := deadline - monotonic()) > 0 and sel.select(remaining):
                    data = os.read(proc.stdout.fileno(), 4096)
                    if not data:
                        break
                    log += data
                    if not skip and b"Hit any key to stop autoboot" in log:
                        proc.stdin.write(b" ")
                        proc.stdin.flush()
                        skip = True
                    if not sent and b"=> " in log:
                        commands = b"virtio scan; fatload virtio 0:0 0x84000000 eidolon.Image; "
                        if variant == "vendor DTB":
                            commands += b"fatload virtio 0:0 0x85000000 board.dtb; booti 0x84000000 - 0x85000000"
                        else:
                            commands += b"fdt move ${fdtcontroladdr} 0x85000000 0x20000; fdt addr 0x85000000; "
                            if variant == "foreign DTB":
                                commands += b"fdt set / compatible eidolon,unsupported; "
                            commands += b"booti 0x84000000 - 0x85000000"
                        proc.stdin.write(commands + b"\n")
                        proc.stdin.flush()
                        sent = True
                    if len(log) > 65536 or b"eidolon: RV64 supervisor boot OK" in log:
                        break
                    if b"eidolon: unsupported or malformed DTB" in log:
                        break
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
    return log.decode("ascii", errors="replace")


def main(qemu, sbi, uboot, mformat, mcopy, image, dtb=""):
    image = Path(image).resolve()
    verify_header(image)
    print(subprocess.check_output([qemu, "--version"], timeout=10, text=True).splitlines()[0])
    print("Test machine: QEMU virt surrogate, not JH7110")
    dir_out = image.parent
    with TemporaryDirectory(prefix="eidolon-boot-") as d:
        disk = Path(d) / "fat.img"
        with disk.open("wb") as f:
            f.truncate(64 * (1 << 20))
        subprocess.run([mformat, "-i", str(disk), "-F", "::"], check=True, timeout=15)
        subprocess.run([mcopy, "-i", str(disk), str(image), "::eidolon.Image"], check=True, timeout=15)
        cases = [("generic DTB", "profile=qemu-virt (surrogate)"), ("foreign DTB", "unsupported or malformed DTB")]
        if dtb:
            dtb = Path(dtb).resolve()
            print(f"Optional board DTB SHA-256: {sha256(dtb.read_bytes()).hexdigest()}")
            subprocess.run([mcopy, "-i", str(disk), str(dtb), "::board.dtb"], check=True, timeout=15)
            cases += [("vendor DTB", "profile=visionfive-2-")]
        for i, (variant, profile) in enumerate(cases, 1):
            log = boot(qemu, sbi, uboot, disk, variant)
            (dir_out / f"qemu-booti-{i}.txt").write_text(log)
            if not (re.search(r"OpenSBI v", log) and re.search(r"U-Boot [0-9]", log)
                    and "Starting kernel" in log and re.search(r"Moving Image from 0x0*84000000 to 0x0*80200000", log)
                    and "image=0x0000000080200000" in log and f"{image.stat().st_size} bytes read" in log):
                raise ValueError(f"{variant}: did not relocate and run the FAT-loaded Image through U-Boot")
            if profile not in log:
                raise ValueError(f"{variant}: missing expected profile {profile}")
            ok = "eidolon: RV64 supervisor boot OK" in log
            if ok != (variant != "foreign DTB"):
                raise ValueError(f"{variant}: unexpected boot result")
            print(f"{variant}:")
            for line in log.splitlines():
                if line.startswith(("OpenSBI v", "U-Boot ", "Moving Image", "eidolon:")):
                    print(line)


if __name__ == "__main__":
    main(*sys.argv[1:])
