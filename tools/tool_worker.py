"""Entry point mounted read-only inside the host tool sandbox."""

from pathlib import Path
import shutil
import subprocess
import sys


def run(*argv):
    return subprocess.run(argv, stdin=subprocess.DEVNULL).returncode


def boot():
    built = run("/usr/bin/make", "-s", "-j2", "OUT=out", "out/boot/BOOTX64.EFI")
    if built:
        return built
    esp = Path("/tmp/esp/EFI/BOOT")
    esp.mkdir(parents=True)
    shutil.copyfile("out/boot/BOOTX64.EFI", esp/"BOOTX64.EFI")
    firmware = Path("/usr/share/OVMF")
    for suffix in ("_4M", ""):
        code, var = (firmware/f"OVMF_{name}{suffix}.fd" for name in ("CODE", "VARS"))
        if code.is_file() and var.is_file():
            break
    else:
        print("OVMF firmware unavailable", flush=True)
        return 1
    shutil.copyfile(var, "/tmp/vars.fd")
    command = ["/usr/bin/qemu-system-x86_64", "-machine", "q35", "-accel", "tcg,tb-size=32", "-cpu", "qemu64",
               "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-monitor", "none",
               "-nic", "none", "-no-reboot", "-serial", "stdio",
               "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
               "-drive", "if=pflash,format=raw,unit=1,file=/tmp/vars.fd",
               "-drive", "if=none,id=boot,format=raw,readonly=on,file=fat:/tmp/esp",
               "-device", "virtio-blk-pci,drive=boot,disable-legacy=on,bootindex=1,bus=pcie.0,addr=0x03"]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE) as qemu:
        tail = b""
        kernel_seen = False
        try:
            while block := qemu.stdout.read1(8192):
                sys.stdout.buffer.write(block)
                sys.stdout.buffer.flush()
                scan = tail+block
                tail = scan[-256:]
                kernel_seen |= b"\nEIDOLON_KERNEL_OK " in scan
                if kernel_seen and b"\nEIDOLON_PCI_DONE " in scan:
                    print("\nqemu: boot-complete", flush=True)
                    return 0
            print(f"\nqemu: exit={qemu.wait()}", flush=True)
            return 1
        finally:
            if qemu.poll() is None:
                qemu.kill()


def main():
    print("EIDOLON_TOOL_SANDBOX_READY", flush=True)
    kind, profile = sys.argv[1:]
    status = run("/usr/bin/tar", "-xf", "/input/tree.tar")
    if not status and Path("/input/patch").stat().st_size:
        status = run("/usr/bin/git", "apply", "--whitespace=nowarn", "/input/patch")
    if status:
        return status
    if kind == "1" and profile == "fixed-point":
        return run("/usr/bin/python3", "tests/bootstrap/fixed_point.py", "/tmp/fixed-point")
    if kind == "1" and profile == "differential":
        return run("/usr/bin/python3", "tests/bootstrap/differential.py")
    if kind == "2" and profile == "q35-seed":
        return boot()
    return 1


if __name__ == "__main__":
    sys.exit(main())
