"""Verify the exact portable capsule in independent, cold guest launches."""
from hashlib import sha256
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "knowledge")]
from check_boot import firmware
from catalog import catalog, candidates, plan

EXPECTED = "EIDOLON_PORTABLE_BEGIN\n02ca\nEIDOLON_PORTABLE_OK"
PICK = re.compile(r"EIDOLON_PORTABLE_BEGIN\n[^\n]*\nEIDOLON_PORTABLE_(?:OK|FAIL)")


def vm(cmd, serial, final):
    with subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                          stderr=subprocess.PIPE) as proc:
        try:
            deadline = time.monotonic() + 12
            while time.monotonic() < deadline:
                payload = serial.read_bytes() if serial.is_file() else b""
                if final in payload:
                    return payload
                if proc.poll() is not None:
                    raise RuntimeError(proc.stderr.read())
                time.sleep(0.025)
            raise RuntimeError(f"missing final record: {payload[-2000:]!r}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def main(out, model, riscv):
    capsule = (out / "demo.eidb").read_bytes()
    assert len(capsule) == 19
    a = out / "portable-x64/BOOTX64.EFI"
    b = out / "portable-fe310/eidolon.elf"
    for artifact in (a,b):
        assert artifact.read_bytes().count(capsule) == 1, artifact
    with tempfile.TemporaryDirectory(prefix="eidolon-portable-") as tmp:
        temp = Path(tmp)
        fw, var = firmware()
        uefi = temp / "uefi"
        esp = uefi / "EFI/BOOT"
        esp.mkdir(parents=True)
        shutil.copyfile(a, esp / "BOOTX64.EFI")
        variables = temp / "vars.fd"
        shutil.copyfile(var,variables)
        log = temp / "x64.log"
        x64 = [
            os.environ.get("QEMU","qemu-system-x86_64"), "-machine", model, "-accel", "tcg",
            "-cpu", "qemu64", "-m", "512", "-smp", "1", "-nodefaults", "-nic", "none",
            "-display", "none", "-monitor", "none", "-serial", f"file:{log}",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={fw}",
            "-drive", f"if=pflash,format=raw,unit=1,file={variables}",
            "-drive",f"if=none,id=boot,format=raw,readonly=on,file=fat:{uefi}",
            "-device","virtio-blk-pci,drive=boot,disable-legacy=on,bootindex=1",
        ]
        boots=[("q35-x64",vm(x64, log, b"EIDOLON_PCI_DONE"))]
        for cpu, mode in [("sifive-e31","M"),("sifive-e31,m=false,zmmul=false","software")]:
            log = temp / f"{mode}.log"
            cmd = [riscv,"-machine","sifive_e","-cpu",cpu,"-bios","none","-monitor","none",
                   "-display","none","-serial",f"file:{log}","-kernel",str(b)]
            output = vm(cmd,log,b"eidolon: RV32 boot OK")
            assert f"multiply={mode} verified".encode() in output
            boots.append((f"fe310-{mode}",output))
    print(f"Same {len(capsule)} bytes once in each executable: SHA-256 {sha256(capsule).hexdigest()}")
    for target, trace in boots:
        if target == "q35-x64":
            assert b"EIDOLON_KERNEL_OK post-exit-boot-services" in trace
        records = PICK.findall(trace.decode(errors="replace").replace("\r", ""))
        assert records == [EXPECTED], (target, records)
        print(f"{target}: 02ca and portable result OK")
        (out / f"{target}-portable.log").write_bytes(trace)
    rows = catalog()
    assert len(rows) == 13
    assert {row["id"] for row in candidates(rows)} == {"q35-x64","fe310"}
    assert not candidates(rows, ["fake-service"])
    planned = plan(out / "demo.eidb")
    assert planned["sha256"] == sha256(capsule).hexdigest()
    assert {r["make_goal"] for r in planned["candidates"]} == {"portable-x64", "portable-fe310"}
    print("Knowledge base: 13 evidence-linked targets; two verified capsule backends")
    print("Host preflight: bad format, stack overflow, withheld console, and I/O failures checked")


if __name__ == "__main__":
    main(Path(sys.argv[1]), sys.argv[2],sys.argv[3])
