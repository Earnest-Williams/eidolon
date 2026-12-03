#!/usr/bin/env python3
"""Prove a Q35 PCIe extended read and independent conventional fallback."""
import argparse
import os
from pathlib import Path
import re
import struct
import tempfile

from check_boot import firmware, test


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    parser.add_argument("--timeout", type=float, default=25)
    args = parser.parse_args()
    try:
        code, variables = firmware()
        with tempfile.TemporaryDirectory(prefix="eidolon-ecam-") as directory:
            tmp = Path(directory)
            probe = tmp / "probe.raw"
            disk = b"Eidolon PCIe ECAM verification\n".ljust(1024 * 1024, b"\0")
            probe.write_bytes(disk)

            def boot(name, extra=()):
                wire = test(args, (name, "boot", b"01:00.0", True), code, variables, probe,
                            extra=extra, layout="bridge-decoy")
                return wire, (args.build_dir / "serial" / f"{name}.log").read_bytes()

            good, serial = boot("ecam-enabled")
            require(re.search(rb"^EIDOLON_PCI_CONFIG ecam segment=0000 base=[0-9a-f]{16} buses=00-ff\r?$",
                              serial, re.MULTILINE), "Q35 did not select ECAM")
            # QEMU's PCIe root port exposes Advanced Error Reporting (ID 1).
            # The address is 0x100, not an alias of its ordinary PCI vendor ID.
            require(re.search(rb"^EIDOLON_PCIE_EXT bdf=00:06\.0 offset=0100 cap=0001 version=[1-9a-f]\r?$",
                              serial, re.MULTILINE), "No extended AER read on the Q35 root port")
            print("PCIe ECAM Q35: root-port AER read at 0x100 and downstream storage discovery PASS")

            # OVMF installs the additional table delivered by QEMU. Its
            # presence must not make either MCFG allocation authoritative.
            table = tmp / "duplicate-mcfg.payload"
            table.write_bytes(struct.pack("<QQHBBI", 0, 0xE0000000, 0, 0, 255, 0))
            fallback, serial = boot("ecam-duplicate",
                                    ("-acpitable", f"sig=MCFG,rev=1,data={table}"))
            require(b"EIDOLON_PCI_CONFIG legacy\r\n" in serial and
                    b"EIDOLON_PCIE_EXT" not in serial and fallback == good,
                    "Duplicate MCFG did not fall back without changing inventory requirements")
            require(probe.read_bytes() == disk, "Read-only PCI probe fixture changed")
            print("PCIe ECAM Q35: duplicate MCFG refused, legacy scan preserved the build plan PASS")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
