"""Cold-boot three RP06 disk prefixes; no simulator deposits or LOAD command."""
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from disk import COOKIE_OFFSET, validate_disk

EXPECTED_CRC = bytes.fromhex("2639f4cb")
MARKERS = (
    "eidolon: VMB loaded RP06 stage two",
    "eidolon: SID identifies VAX-11/780 family",
    "eidolon: MOVC3 and RAM canary OK",
    "eidolon: native CRC32 CBF43926 verified",
    "eidolon: VAX-11/780 boot OK",
)


def boot(sim, raw):
    with TemporaryDirectory(prefix="eidolon-vax-") as d:
        home = Path(d)
        image = home / "eidolon-rp06.dsk"
        image.write_bytes(raw)
        (home / "boot.ini").write_text(
            "set cpu 8M\nset rp0 rp06\nattach -r rp0 eidolon-rp06.dsk\nboot rp0\nexit\n"
        )
        p = subprocess.run([sim, "boot.ini"], cwd=home, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15, check=True)
        if image.read_bytes() != raw:
            raise ValueError("simulator unexpectedly modified attached disk")
    out = p.stdout.decode("ascii", errors="replace")
    if not all(s in out for s in ("VAX 11/780 simulator", "HALT instruction", "boot rp0")):
        raise ValueError("missing VAX-11/780, disk boot, or final guest halt:\n" + out)
    return out


def check(sim, disk):
    validate_disk(disk)
    log = boot(sim, disk)
    lines = tuple(x for x in log.splitlines() if x.startswith("eidolon:"))
    if lines != MARKERS:
        raise ValueError("positive guest self-tests did not complete:\n" + log)
    print(log.strip())
    print("RP06 prefix unchanged after cold boot; SHA-256:", sha256(disk).hexdigest())
    last = bytearray(disk)
    last[COOKIE_OFFSET] ^= 1
    bad = boot(sim, last)
    if "eidolon: VAX seed self-test failed" not in bad or MARKERS[0] in bad or MARKERS[-1] in bad:
        raise ValueError("last-sector mutation was not detected:\n" + bad)
    print("last-sector mutation: loaded boot block, but stage two rejected the media")
    if disk.count(EXPECTED_CRC) != 1:
        raise ValueError("cannot unambiguously find expected CRC")
    wrong = disk.replace(EXPECTED_CRC, bytes([EXPECTED_CRC[0] ^ 1]) + EXPECTED_CRC[1:])
    bad = boot(sim, wrong)
    if MARKERS[2] not in bad or "eidolon: native CRC32 self-test failed" not in bad or MARKERS[-1] in bad:
        raise ValueError("native CRC oracle mutation was not detected:\n" + bad)
    print("CRC oracle mutation: MOVC3 passed, native CRC refused boot success")


if __name__ == "__main__":
    path = sys.argv[1]
    if "/" in path:
        path = str(Path(path).resolve())
    check(path, Path(sys.argv[2]).read_bytes())
