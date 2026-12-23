#!/usr/bin/env python3
"""A deliberately non-acknowledging AP cannot halt the resident."""
import argparse
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_guest_native_source import frame_totals
from check_trial import require
from mkefs import build_image

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--machine", required=True)
p.add_argument("--build-dir", type=Path, required=True)
p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
a = p.parse_args()
a.selector = "guest-native-smp-stall"
a.cpu = "max"
a.smp = 4
code, variables = firmware()
elf = (a.build_dir / "guest/launch-user.elf").read_bytes()
with tempfile.TemporaryDirectory(prefix="eid-ap-stall-") as tmp:
    root = Path(tmp)
    disk = root / "state.raw"
    disk.write_bytes(build_image(256, {"/work/bin/test.elf": elf}, stable_ids=True))
    with boot(a, code, variables, root / "live", disk, 512, "ap-stall") as s:
        before = frame_totals(s)
        s.command("test-ap-stall 1", TOP, b"EIDOLON_AP_STALL_ARMED")
        out = s.command("run --ap 1 --time 4000 /work/bin/test.elf spin", TOP, b"EIDOLON_BG_START")
        if b"EIDOLON_LAUNCH_END" not in out:
            out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
        require(b"reason=core-offline" in out and b"backing-retained" in out and
                b"EIDOLON_AP_QUARANTINE retained until reboot" in out, repr(out))
        after = frame_totals(s)
        require(after != before, "the offline AP backing was reclaimed")
        s.command("jobs", TOP, b"EIDOLON_BG_JOBS live=0")
        s.command("run --ap 1 /work/bin/test.elf", TOP, b"application-processor-unavailable")
        out = s.command("run --ap 2 /work/bin/test.elf which-cpu", TOP)
        if b"EIDOLON_LAUNCH_END" not in out:
            out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
        require(b"LAUNCH LOCAL APIC 0\r" in out and b"EIDOLON_NATIVE_AP_EXEC slot=02" in out and
                b"reason=exit" in out, repr(out))
        require(frame_totals(s) == after, "a healthy AP consumed the quarantined backing")
        # Losing a child AP must also keep the allocator's charged ancestor
        # records intact when its otherwise healthy parent ends.
        s.command("test-ap-stall 2", TOP, b"EIDOLON_AP_STALL_ARMED")
        out = s.command("run --child-ap 2 --grant spawn,random,file:/work/bin/test.elf "
                        "--time 5000 --memory 8388608 /work/bin/test.elf parent-exit", TOP)
        if b"EIDOLON_LAUNCH_END" not in out:
            out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
        require(b"slot=02 backing-retained" in out and
                out.count(b"EIDOLON_AP_QUARANTINE retained until reboot") >= 2, repr(out))
        require(frame_totals(s) != after, "a lost child's ancestry was reclaimed")
        s.command("run --ap 2 /work/bin/test.elf", TOP, b"application-processor-unavailable")
        out = s.command("run --ap 3 /work/bin/test.elf which-cpu", TOP)
        if b"EIDOLON_LAUNCH_END" not in out:
            out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\r\n")
        require(b"LAUNCH LOCAL APIC 0\r" in out and b"EIDOLON_NATIVE_AP_EXEC slot=03" in out and
                b"reason=exit" in out, repr(out))
        s.command("generation", TOP, b"generation 0001")
print("Q35 stalled AP: console and peer alive, backing quarantined, core remains offline PASS")
