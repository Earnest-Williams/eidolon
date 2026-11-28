"""Validate and cold-boot the same FE310 ELF with and without hardware M."""
from pathlib import Path
import os
from selectors import DefaultSelector, EVENT_READ
from struct import unpack_from
import subprocess
import sys
from time import monotonic

FLASH = 0x20400000
DTIM = 0x80000000
BOOT_OK = b"eidolon: RV32 boot OK"


def image_layout(raw):
    if raw[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected ELF32 little-endian image")
    kind, machine, version, entry, phoff = unpack_from("<HHIII", raw, 16)
    entsize, n = unpack_from("<HH", raw, 42)
    if (kind, machine, version, entry, entsize) != (2, 243, 1, FLASH, 32):
        raise ValueError("not an executable RV32 XIP image at FE310 reset address")

    load = [hdr for i in range(n)
            if (hdr := unpack_from("<8I", raw, phoff + i * entsize))[0] == 1]
    if len(load) != 2:
        raise ValueError("expected two PT_LOAD ranges")
    _, off, v, p, filesz, size, flags, _ = load[0]
    if (v, p, flags) != (FLASH, FLASH, 5) or not 0 < filesz == size <= 1 << 20 or off + size > len(raw):
        raise ValueError("invalid XIP range")
    _, _, v, p, filesz, size, flags, _ = load[1]
    if (v, p, filesz, flags) != (DTIM, DTIM, 0, 6) or not 4 <= size <= 12 * 1024:
        raise ValueError("invalid DTIM zero-fill range")
    return p


def boot(qemu, elf, cpu, ram):
    cmd = [qemu, "-machine", "sifive_e", "-cpu", cpu, "-bios", "none",
           "-monitor", "none", "-display", "none", "-serial", "stdio", "-kernel", str(elf),
           # Do not supply cpu-num: this only poisons DTIM and leaves reset PC alone.
           "-device", f"loader,addr=0x{ram:x},data=0xa5a5a5a5,data-len=4"]
    result = bytearray()
    deadline = monotonic() + 10
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
        try:
            with DefaultSelector() as sel:
                sel.register(proc.stdout, EVENT_READ)
                while (remaining := deadline - monotonic()) > 0 and sel.select(remaining):
                    data = os.read(proc.stdout.fileno(), 4096)
                    if not data:
                        break
                    result += data
                    if BOOT_OK + b"\r\n" in result or len(result) > 65536:
                        break
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
    return result.decode("ascii", errors="replace").splitlines()


def run(qemu, elf):
    print(subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0])
    ram = image_layout(elf.read_bytes())
    print("ELF32: XIP entry 0x20400000; DTIM at 0x80000000; no initialized RAM payload")
    for cpu, expect_m in (("sifive-e31", True), ("sifive-e31,m=false,zmmul=false", False)):
        lines = boot(qemu, elf, cpu, ram)
        print(f"{cpu}:\n" + "\n".join(lines))
        if len(lines) != 5 or lines[0] != "eidolon: RV32 entry board=sifive-fe310":
            raise ValueError("missing or unexpected FE310 serial output")
        observed, hart = lines[1].removeprefix("eidolon: misa=").split(" hart=")
        if (bool(int(observed, 16) & 0x1000) != expect_m or
                int(hart, 16) != 0 or int(observed, 16) >> 30 != 1):
            raise ValueError("unexpected hardware misa or hart ID")
        branch = "M" if expect_m else "software"
        if lines[2:] != ["eidolon: BSS and shared SHA-256 OK", f"eidolon: multiply={branch} verified",
                         BOOT_OK.decode()]:
            raise ValueError("wrong self-test result or dispatch")
    print("Same ELF: default hardware M and CPU-masked software fallback both verified")


if __name__ == "__main__":
    run(sys.argv[1], Path(sys.argv[2]))
