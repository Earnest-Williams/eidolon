"""Boot the exact same FE310 ELF with live M enabled and masked."""
import hashlib
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ports/fe310"))
from check import boot, image_layout, BOOT_OK


def main(qemu, elf):
    ram = image_layout(elf.read_bytes())
    for cpu, expected, status, binding in (
        ("sifive-e31", "M", 3, 2),
        ("sifive-e31,m=false,zmmul=false", "software", 1, 1),
    ):
        wire = bytes((1, 1, 2, status, 1, binding, 0, 0)) + b"rv32-multiply"
        key = hashlib.sha256(wire.ljust(40, b"\0")).hexdigest()
        lines = boot(qemu, elf, cpu, ram)
        assert any(line.startswith("eidolon: misa=") and
                   bool(int(line.split()[1].split("=")[1], 16) & 0x1000) == (binding == 2)
                   for line in lines), lines
        assert f"EIDOLON_FE310_RECIPE binding={expected} key={key}" in lines, lines
        assert lines[-4:] == ["EIDOLON_PORTABLE_BEGIN", "02ca", "EIDOLON_PORTABLE_OK", BOOT_OK.decode()], lines
        print(f"{cpu}: {expected} binding {key}; capsule=02ca", flush=True)


if __name__ == "__main__":
    main(sys.argv[1], Path(sys.argv[2]))
