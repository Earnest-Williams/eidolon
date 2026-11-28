"""Cold boot the delivered ROM in EmulatorKit's RC2014/68B50 machine."""
import errno
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import time
import tty

BANNER = b"eidolon: Z80 reset / RC2014"
RAM = b"eidolon: SRAM and Z80 LDIR/IX OK"
CRC = b"eidolon: CRC-16/CCITT-FALSE 29B1 OK"
BOOT = b"eidolon: Z80 boot OK"
HELP = b"eidolon: ? help, T retest SRAM and CRC"
FAIL = b"eidolon: CRC-16 self-test FAILED"


class Console:
    def __init__(self, emu, rom):
        self.master, slave = pty.openpty()
        self.got = bytearray()
        try:
            tty.setraw(slave)
            self.proc = subprocess.Popen(
                [emu, "-m", "z80", "-8", "-r", str(rom)],
                stdin=slave, stdout=slave, stderr=subprocess.PIPE,
            )
        except Exception:
            os.close(self.master)
            raise
        finally:
            os.close(slave)

    def pump(self, delay):
        ready, _, _ = select.select([self.master], [], [], delay)
        if ready:
            try:
                self.got.extend(os.read(self.master, 4096))
            except OSError as exc:
                if exc.errno != errno.EIO:
                    raise

    def wait(self, marker, times=1):
        deadline = time.monotonic() + 5
        while self.got.count(marker) < times:
            if self.proc.poll() is not None or time.monotonic() >= deadline:
                error = self.proc.stderr.read() if self.proc.poll() is not None else b""
                raise RuntimeError(f"Missing {marker!r}; received {self.got!r} {error!r}")
            self.pump(0.05)

    def send(self, raw):
        os.write(self.master, raw)

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=1)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.proc.stderr.close()
        os.close(self.master)


def check(emu, rom):
    data = rom.read_bytes()
    # DI and LD SP,0 must be the first instructions in this exact board image.
    assert len(data) == 8192 and data[:4] == b"\xf3\x31\x00\x00"
    test = b"123456789\xb1\x29"
    assert data.count(test) == 1
    with tempfile.TemporaryDirectory() as dirname:
        tmp = Path(dirname)
        pristine = tmp / "eidolon.rom"
        pristine.write_bytes(data)
        dev = Console(emu, pristine)
        try:
            dev.wait(BOOT)
            dev.send(b"?")
            dev.wait(HELP)
            dev.send(b"T")
            dev.wait(BOOT, 2)
            assert dev.got.count(BANNER) == 1
            assert dev.got.count(RAM) == dev.got.count(CRC) == 2
            assert [dev.got.index(s) for s in (BANNER, RAM, CRC, BOOT, HELP)] == sorted(
                [dev.got.index(s) for s in (BANNER, RAM, CRC, BOOT, HELP)])
            print(bytes(dev.got).decode("ascii").strip())
        finally:
            dev.close()
        assert pristine.read_bytes() == data

        changed = tmp / "bad-crc.rom"
        changed.write_bytes(data.replace(test, b"123456789\xb0\x29"))
        dev = Console(emu, changed)
        try:
            dev.wait(FAIL)
            dev.send(b"?T")
            deadline = time.monotonic() + 0.15
            while time.monotonic() < deadline:
                dev.pump(0.03)
            assert RAM in dev.got and BOOT not in dev.got and HELP not in dev.got
            print(bytes(dev.got).decode("ascii").strip())
        finally:
            dev.close()
    print("RC2014: reset ROM, serial receive and retest passed; bad oracle fails closed")


if __name__ == "__main__":
    check(sys.argv[1], Path(sys.argv[2]))
