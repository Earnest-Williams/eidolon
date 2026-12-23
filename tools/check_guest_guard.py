#!/usr/bin/env python3
"""Replay R4: the guard and the virtual CPU profile (docs/native-replay.md).

On QEMU Q35 under TCG, for the max, Haswell and Nehalem CPU models, with two
vCPUs on the multiprocessor image:

- each fixture image is classified as tools/guard_scan.py classifies it
  (clean, guarded or overflow, and how many starts);
- cpuid in a guarded image is answered from the virtual profile, which is
  the CPU's own answer through the masks below, identical on the boot
  processor and an application processor; an overflow image runs cpuid
  natively;
- a cpuid start hidden inside a mov's immediate is not trapped when the mov
  runs and is trapped when a jump lands on it;
- rdrand, rdseed, xbegin and rdpid end the program as invalid instructions,
  whatever the CPU model offers;
- the launch fixture's which-cpu reads APIC ID 0 on an application processor;
- the profile is consistent with the machine contract (XSAVE and the AVX
  family only with the XCR0 that enables them; leaf 0xD reports that XCR0),
  and xgetbv(0) answers that XCR0 while xgetbv(1) ends the program;
- the boot reports the profile's id, and a recording carries the whole
  profile, its id and its guarantee: exact for a clean image, conditional
  for a guarded one; an overflow image runs but is not recorded;
- a recorded run replays exactly, from the recorded profile.
"""

import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))

from check_boot import firmware  # noqa: E402
from check_guest_record import fetch  # noqa: E402
from check_guest_replay import exact, recorded  # noqa: E402
from check_guest_worker import TOP, boot  # noqa: E402
from check_trial import require  # noqa: E402
from guard_scan import scan  # noqa: E402
from mkefs import build_image  # noqa: E402

FIXTURES = {
    "/work/bin/cpuid.elf": "guard-cpuid.elf",
    "/work/bin/rand.elf": "guard-rand.elf",
    "/work/bin/tsx.elf": "guard-tsx.elf",
    "/work/bin/overflow.elf": "guard-overflow.elf",
    "/work/bin/launch.elf": "launch-user.elf",
    "/work/bin/clean.elf": "guard-clean.elf",
}
PROFILE = re.compile(
    rb"EIDOLON_VCPU_PROFILE kind=native-derived format=01 policy=01 leaves=([0-9a-f]{2}) "
    rb"id=([0-9a-f]{32})\r?\n"
)
CONTRACT = re.compile(rb"EIDOLON_MACHINE_CONTRACT cr0=[0-9a-f]+ cr4=([0-9a-f]+) xcr0=([0-9a-f]+) ")
OSXSAVE = 1 << 18
BEGIN = re.compile(
    rb"EIDOLON_LAUNCH_BEGIN path=(\S+) [^\r\n]* guard=(clean|guarded|overflow) "
    rb"guard-starts=(\d+)\r?\n"
)
# What TCG does with the two ways a program can suppress a breakpoint,
# measured on QEMU 8.2 (and checked by CI on 10): see the plan's "The guard as built".
ESCAPES = {b"rf": b"escaped", b"ss": b"trapped"}
LEAF = re.compile(
    rb"GUARD CPUID ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8})"
)


def bits(*positions: int) -> int:
    return sum(1 << p for p in positions)


# The profile, written from the plan rather than the kernel: which bits of
# the CPU's own answer reach a program.
LEAF1_ECX = bits(0, 1, 9, 12, 13, 19, 20, 22, 23, 25, 26, 27, 28, 29)
LEAF1_EDX = bits(0, 4, 8, 15, 19, 23, 24, 25, 26)
LEAF7_EBX = bits(3, 5, 8, 9, 19, 29)
EXT1_ECX = bits(0, 5)
EXT1_EDX = bits(20, 29)

Leaves = dict[int, tuple[int, int, int, int]]


def leaves(out: bytes) -> Leaves:
    found: Leaves = {}
    for m in LEAF.finditer(out):
        a, b, c, d = (int(x, 16) for x in m.groups()[1:])
        found[int(m.group(1), 16)] = (a, b, c, d)
    require(len(found) == 8, f"expected eight leaves {out[-1500:]!r}")
    return found


def expected(native: Leaves, cr4: int, xcr0: int) -> Leaves:
    """What the virtual profile answers, given the CPU's own leaves and the
    machine contract: XSAVE and OSXSAVE only with OSXSAVE in CR4, the AVX
    family (AVX, FMA, F16C, AVX2) only when XCR0 enables SSE and AVX state,
    and leaf 0xD subleaf 0 reporting exactly that XCR0."""
    xsave, avx = bool(cr4 & OSXSAVE), xcr0 & 6 == 6
    top = native[0][0]
    served = 0xD if xsave and top >= 0xD else 7 if top >= 7 else 1
    want: Leaves = {k: (0, 0, 0, 0) for k in native}
    want[0] = (served, native[0][1], native[0][2], native[0][3])
    a, b, c, d = native[1]
    c &= LEAF1_ECX
    if not xsave:
        c &= ~bits(26, 27)
    if not avx:
        c &= ~bits(12, 28, 29)
    want[1] = (a, (b & 0xFF00) | (1 << 16), c, d & LEAF1_EDX)
    if top >= 7:
        want[7] = (0, native[7][1] & LEAF7_EBX & (~bits(5) if not avx else ~0), 0, 0)
    if served >= 0xD:
        size = native[0xD][1]
        want[0xD] = (xcr0 & 0xFFFFFFFF, size, size, xcr0 >> 32)
    ext = native[0x80000000][0]
    want[0x80000000] = (0x80000001 if ext >= 0x80000001 else 0x80000000, 0, 0, 0)
    if ext >= 0x80000001:
        e = native[0x80000001]
        want[0x80000001] = (0, 0, e[2] & EXT1_ECX, e[3] & EXT1_EDX)
    return want


def run(s: Any, command: str, *markers: bytes) -> bytes:
    at = len(s.log)
    s.command(command, TOP)
    for marker in markers:
        if marker not in s.log[at:]:
            s.wait(marker)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_END")
    if b"\n" not in s.log[s.log.rfind(b"EIDOLON_LAUNCH_END") :]:
        s.wait(b"\n")
    return bytes(s.log[at:])


def classes(s: Any, images: dict[str, bytes]) -> None:
    for path, image in images.items():
        out = run(s, f"run {path}")
        m = BEGIN.search(out)
        if m is None or m.group(1).decode() != path:
            raise RuntimeError(f"{path}: {out[-800:]!r}")
        oracle = scan(image)
        count = min(len(oracle.starts), 5)
        require(
            (m.group(2).decode(), int(m.group(3))) == (oracle.kind, count),
            f"{path}: kernel {m.group(2)!r}/{m.group(3)!r}, oracle {oracle.kind}/{count}",
        )


def profile(args: argparse.Namespace, code: Path, variables: Path, cpu: str) -> None:
    ns = argparse.Namespace(
        **vars(args),
        cpu=cpu,
        smp=2,
        memory=512,
        image="guest-native-smp-probe",
        selector="guest-native-smp-probe",
        fixtures=False,
    )
    images = {p: (args.build_dir / "guest" / f).read_bytes() for p, f in FIXTURES.items()}
    with tempfile.TemporaryDirectory(prefix="eidolon-r4-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, images, stable_ids=True))
        with boot(ns, code, variables, root / "vm", disk, 512, f"r4-{cpu}") as s:
            boot_log = bytes(s.log)
            booted = PROFILE.search(boot_log)
            contract = CONTRACT.search(boot_log)
            require(
                booted is not None and contract is not None, f"{cpu}: no profile or contract line"
            )
            assert booted is not None and contract is not None
            cr4, xcr0 = int(contract.group(1), 16), int(contract.group(2), 16)
            classes(s, images)

            native = leaves(run(s, "run /work/bin/overflow.elf cpuid", b"GUARD DONE"))
            boot_core = run(s, "run /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            virtual = leaves(boot_core)
            want = expected(native, cr4, xcr0)
            require(virtual == want, f"{cpu}: profile {virtual} != {want}")
            require(native[1][1] >> 24 == 0, f"{cpu}: the boot processor's APIC ID")
            ap = run(s, "run --ap 1 /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            require(
                leaves(ap) == virtual and b"EIDOLON_NATIVE_AP_EXEC slot=01" in ap,
                f"{cpu}: the profile differs on an application processor {ap[-1500:]!r}",
            )
            vendor = re.search(rb"GUARD CPUID vendor=(.{12})\r?\n", boot_core)
            require(vendor is not None, f"{cpu}: no vendor")
            assert vendor is not None
            require(
                b"GUARD HIDDEN MOV 00c3a20f" in boot_core
                and b"GUARD HIDDEN JUMP vendor=" + vendor.group(1) in boot_core,
                f"{cpu}: the hidden start {boot_core[-800:]!r}",
            )

            for path, mode in (
                ("/work/bin/rand.elf", "rdrand"),
                ("/work/bin/rand.elf", "rdseed"),
                ("/work/bin/tsx.elf", "xbegin"),
                ("/work/bin/tsx.elf", "rdpid"),
            ):
                out = run(s, f"run {path} {mode}")
                require(
                    b"reason=fault detail=invalid-instruction" in out
                    and re.search(rb"GUARD [A-Z]+ RAN [0-9a-f]", out) is None,
                    f"{cpu} {mode}: {out[-800:]!r}",
                )

            # A program can suppress its own breakpoint (docs/native-replay.md,
            # "What the guard does not promise"); record what this CPU model does.
            out = run(s, "run --ap 1 /work/bin/cpuid.elf rf-escape ss-escape", b"GUARD DONE")
            escapes = dict(re.findall(rb"GUARD ESCAPE (rf|ss)-escape (trapped|escaped)", out))
            require(set(escapes) == {b"rf", b"ss"}, f"{cpu}: escape probes {out[-800:]!r}")
            require(
                escapes == ESCAPES,
                f"{cpu}: escapes {escapes!r}, expected {ESCAPES!r}; update the plan's TCG results",
            )

            # XCR0 as the profile promises; any other index is absent.
            out = run(s, "run /work/bin/rand.elf xgetbv0 xgetbv1")
            got = re.search(rb"GUARD XGETBV0 ([0-9a-f]{16})\r?\n", out)
            require(
                (got is not None and int(got.group(1), 16) == xcr0) == bool(cr4 & OSXSAVE),
                f"{cpu}: xgetbv(0) {out[-800:]!r}",
            )
            require(
                b"detail=invalid-instruction" in out and b"GUARD XGETBV1 RAN 0" not in out,
                f"{cpu}: xgetbv(1) {out[-800:]!r}",
            )

            # An overflow image runs, but unrecorded.
            out = run(s, "run --record /work/bin/overflow.elf cpuid", b"GUARD DONE")
            require(
                b"EIDOLON_RECORDING_REFUSED reason=guard-overflow" in out
                and b"EIDOLON_RECORDING_BEGIN" not in out
                and b"reason=exit" in out,
                f"{cpu}: overflow recording {out[-800:]!r}",
            )

            out = run(s, "run --ap 1 /work/bin/launch.elf which-cpu", b"LAUNCH LOCAL APIC")
            require(
                b"LAUNCH LOCAL APIC 0\r" in out and b"EIDOLON_NATIVE_AP_EXEC slot=01" in out,
                f"{cpu}: which-cpu on an application processor {out[-800:]!r}",
            )

            out = run(s, "run --record /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            begin = re.search(
                rb"EIDOLON_RECORDING_BEGIN [^\r\n]* guarantee=(\w+) profile=([0-9a-f]{32})", out
            )
            require(
                begin is not None and begin.groups() == (b"conditional", booted.group(2)),
                f"{cpu}: recording begin {out[-800:]!r}",
            )
            _, log = fetch(s, out)
            h = log.header
            require(
                h.guard == 1 and h.guarantee == 2 and h.mediation == 1 and h.guard_starts == 4,
                f"{cpu}: header guard={h.guard} guarantee={h.guarantee} mediation={h.mediation} "
                f"starts={h.guard_starts}",
            )
            require(
                h.profile_id[:16].hex().encode() == booted.group(2)
                and h.profile is not None
                and len(h.profile.leaves) == int(booted.group(1), 16)
                and (h.profile.xcr0, h.profile.cr4) == (xcr0, cr4)
                and all(h.profile.answer(k, 0) == v for k, v in virtual.items()),
                f"{cpu}: recorded profile {h.profile}",
            )
            ident, entries = recorded(out)
            replayed = exact(s, ident, entries, f"{cpu} guarded cpuid")
            require(
                b"guarantee=conditional profile=" + booted.group(2) in replayed,
                f"{cpu}: replay begin {replayed[-1500:]!r}",
            )

            out = run(s, "run --record /work/bin/clean.elf")
            require(b"guarantee=exact" in out, f"{cpu}: clean recording {out[-800:]!r}")
            _, log = fetch(s, out)
            require(log.header.guarantee == 1 and log.header.mediation == 0, f"{cpu}: clean header")
            ident, entries = recorded(out)
            exact(s, ident, entries, f"{cpu} clean image")
    print(
        f"R4 {cpu}: classes match the independent scan; cpuid answers the virtual "
        "profile on both cores and natively when overflowed; the hidden start traps only "
        "when reached; rdrand, rdseed, xbegin, rdpid end invalid; which-cpu reads 0; a "
        "guarded run replays exactly; the profile is consistent with XCR0, carried whole in "
        "the recording with its id and guarantee, and served in replay; overflow is not "
        "recorded PASS",
        flush=True,
    )


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--cpu", action="append", choices=("max", "Haswell", "Nehalem"))
    args = p.parse_args()
    cpus = args.cpu or ["max", "Haswell", "Nehalem"]
    del args.cpu
    code, variables = firmware()
    for cpu in cpus:
        profile(args, code, variables, cpu)


if __name__ == "__main__":
    main()
