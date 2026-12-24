#!/usr/bin/env python3
"""Replay R4: the guard, CPUID faulting and the virtual CPU profile
(docs/native-replay.md).

On QEMU Q35, for each CPU model, with two vCPUs on the multiprocessor
image. Each boot reports cpuid_trap=fault where ring-3 cpuid faults (R4.3)
and cpuid_trap=guard where the debug registers carry it; under TCG it is
always guard, since TCG offers no CPUID faulting.

- each fixture image is classified as tools/guard_scan.py classifies it
  (clean, guarded or overflow, and how many starts), leaving cpuid out
  where it faults;
- cpuid is answered from the virtual profile, which is the CPU's own
  answer through the masks below, identical on the boot processor and an
  application processor, in the default (virtual), exact and recorded
  modes alike, and natively only with --cpu native (never recorded);
- a cpuid start hidden inside a mov's immediate is not caught when the mov
  runs and is caught when a jump lands on it;
- rdrand, rdseed, xbegin and rdpid end the program as invalid instructions
  where the boot probes find the CPU runs them, and otherwise get the
  CPU's own outcome (EIDOLON_MACHINE_SCAN);
- the launch fixture's which-cpu reads APIC ID 0 on an application processor;
- the profile is consistent with the machine contract (XSAVE and the AVX
  family only with the XCR0 that enables them; leaf 0xD reports that XCR0),
  and xgetbv(0) answers that XCR0 while xgetbv(1) ends the program;
- the boot reports the profile's id, and a recording carries the whole
  profile, its id, its guarantee and its mediation: every recording runs
  in exact mode (faulting and stepping) and is exact unless invalidated;
  where cpuid faults, five cpuids are a clean image, and neither way to
  suppress a breakpoint lets cpuid through;
- stepping's invariants and its invalidation paths (with --inject, the
  unsealed path by fault injection);
- a recorded run replays exactly, from the recorded profile.

With --both it boots the guard-only kernel first (EIDOLON_CPUID_TRAP_GUARD,
where cpuid always goes through the debug registers) and then the default
one, and requires the same profile id and answers from both: on a machine
that offers CPUID faulting (--accel kvm --cpu host, or hardware) that is
the two mechanisms compared; under TCG both boots use the guard.
"""

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import re
import sys
import tempfile
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))

from check_boot import firmware  # noqa: E402
from check_guest_record import fetch  # noqa: E402
from check_guest_replay import exact, recorded, replay  # noqa: E402
from check_guest_worker import TOP, boot  # noqa: E402
from check_trial import require  # noqa: E402
from guard_scan import scan  # noqa: E402
from mkefs import build_image  # noqa: E402
from replay_log import MEDIATION_FAULT, MEDIATION_STEP  # noqa: E402

FIXTURES = {
    "/work/bin/cpuid.elf": "guard-cpuid.elf",
    "/work/bin/rand.elf": "guard-rand.elf",
    "/work/bin/tsx.elf": "guard-tsx.elf",
    "/work/bin/overflow.elf": "guard-overflow.elf",
    "/work/bin/launch.elf": "launch-user.elf",
    "/work/bin/clean.elf": "guard-clean.elf",
    "/work/bin/manyrand.elf": "guard-manyrand.elf",
    "/work/bin/step.elf": "guard-step.elf",
}
NATIVE = re.compile(
    rb"EIDOLON_VCPU_NATIVE ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8})"
)
PROFILE = re.compile(
    rb"EIDOLON_VCPU_PROFILE kind=native-derived format=01 policy=01 leaves=([0-9a-f]{2}) "
    rb"id=([0-9a-f]{32})\r?\n"
)
CONTRACT = re.compile(
    rb"EIDOLON_MACHINE_CONTRACT cr0=[0-9a-f]+ cr4=([0-9a-f]+) xcr0=([0-9a-f]+) efer=[0-9a-f]+ "
    rb"cpuid_fault=(0|1|unknown)(?: cpuid_fault_via=(misc-features|hwcr))? "
    rb"cpuid_trap=(fault|guard)\r?\n"
)
SCAN = re.compile(rb"EIDOLON_MACHINE_SCAN scan=([a-z,]+)\r?\n")
MEDIATED = re.compile(rb"EIDOLON_LAUNCH_END [^\r\n]*")


def mediated(out: bytes) -> dict[str, int]:
    """The last launch's mediation counts, by mechanism (R4.3)."""
    ends = MEDIATED.findall(out)
    require(bool(ends), f"no launch end {out[-800:]!r}")
    return {
        k.decode(): int(v) for k, v in re.findall(rb" mediated-(guard|fault|step)=(\d+)", ends[-1])
    }


DEFAULT = "guest-native-smp-probe"
GUARD_ONLY = "guest-native-smp-guard"
OSXSAVE = 1 << 18
BEGIN = re.compile(
    rb"EIDOLON_LAUNCH_BEGIN path=(\S+) [^\r\n]* guard=(clean|guarded|overflow) "
    rb"guard-starts=(\d+) cpu=(virtual|exact|native)\r?\n"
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


def run_refused(s: Any, command: str) -> bytes:
    """A command expected to be refused before any launch."""
    at = len(s.log)
    s.command(command, TOP, b"EIDOLON_LAUNCH_REFUSED")
    return bytes(s.log[at:])


def classes(s: Any, images: dict[str, bytes], faults: bool, scanned: frozenset[str]) -> None:
    for path, image in images.items():
        out = run(s, f"run {path}")
        m = BEGIN.search(out)
        if m is None or m.group(1).decode() != path:
            raise RuntimeError(f"{path}: {out[-800:]!r}")
        oracle = scan(image, faults, scanned)
        count = min(len(oracle.starts), 5)
        require(
            (m.group(2).decode(), int(m.group(3))) == (oracle.kind, count),
            f"{path}: kernel {m.group(2)!r}/{m.group(3)!r}, oracle {oracle.kind}/{count}",
        )


@dataclass(frozen=True)
class Boot:
    """What one boot showed: its trap, the CPU's own leaves when a program
    could read them, the virtual leaves and the profile's id."""

    trap: str
    native: Leaves
    virtual: Leaves
    profile_id: bytes


def check_recording(
    s: Any,
    label: str,
    command: str,
    booted: re.Match[bytes],
    want: tuple[int, str, int, int],
) -> Any:
    """Record command, check its header against want (class, guarantee,
    mediation bits, starts) and replay it exactly; the log."""
    out = run(s, command, b"GUARD DONE")
    guarantee = want[1].encode()
    begin = re.search(
        rb"EIDOLON_RECORDING_BEGIN [^\r\n]* guarantee=(\w+) profile=([0-9a-f]{32})", out
    )
    require(
        begin is not None and begin.groups() == (guarantee, booted.group(2)),
        f"{label}: recording begin {out[-800:]!r}",
    )
    _, log = fetch(s, out)
    h = log.header
    got = (
        h.guard,
        {1: "exact", 2: "conditional"}.get(h.guarantee, "?"),
        h.mediation,
        h.guard_starts,
    )
    require(got == want, f"{label}: header (class, guarantee, mediation, starts) {got} != {want}")
    ident, entries = recorded(out)
    replayed = exact(s, ident, entries, label)
    require(
        b"guarantee=" + guarantee + b" profile=" + booted.group(2) in replayed,
        f"{label}: replay begin {replayed[-1500:]!r}",
    )
    return log


def entries_of(log: Any) -> list[tuple[object, ...]]:
    """A log's entries without stamps: what the program saw, call by call."""
    return [
        (
            e.thread,
            e.kind,
            e.op,
            e.args,
            e.state_digest,
            e.mail_digest,
            tuple(e.presented),
            tuple(sorted(e.changed.items())),
            tuple(e.ranges),
        )
        for e in log.entries
    ]


def native_leaves(boot_log: bytes) -> Leaves:
    found: Leaves = {}
    for m in NATIVE.finditer(boot_log):
        a, b, c, d = (int(x, 16) for x in m.groups()[1:])
        found[int(m.group(1), 16)] = (a, b, c, d)
    require(len(found) == 8, f"expected eight native leaves {boot_log[-1500:]!r}")
    return found


def stepping(
    s: Any, label: str, faults: bool, booted: re.Match[bytes], vendor: bytes, virtual: Leaves
) -> None:
    """Replay R4.4's invariants, on the stepping fixture (overflow either way)."""
    ebx = f"{virtual[0][1]:08x}".encode()
    out = run(
        s, "run --cpu exact /work/bin/step.elf cpuid pushf popf iret split straddle", b"GUARD DONE"
    )
    for line in (
        b"GUARD STEP CPUID " + ebx,  # answered on a stepped page
        b"GUARD STEP PUSHF stepped=00000247 clean=00000247",  # TF never shows
        b"GUARD STEP POPF 00000ad7 00000202",  # popf as the CPU does it
        b"GUARD STEP IRET " + ebx,  # still mediated after an iretq
        b"GUARD STEP SPLIT " + ebx,  # a cpuid across two stepped pages
        b"GUARD STEP STRADDLE 1122334455667788",  # into a stepped page from a clean one
    ):
        require(line in out, f"{label}: stepping: no {line!r} in {out[-1500:]!r}")
    require(mediated(out) == {"step": 3}, f"{label}: stepping mediated {mediated(out)}")
    check_recording(
        s,
        f"{label} stepped fixture",
        "run --record /work/bin/step.elf cpuid pushf popf iret split straddle",
        booted,
        (2, "exact", (MEDIATION_FAULT if faults else 0) | MEDIATION_STEP, 5),
    )
    for mode in ("movss-nop", "movss-reg"):
        out = run(s, f"run --record /work/bin/step.elf {mode}", b"GUARD DONE")
        require(
            re.search(rb"EIDOLON_RECORDING id=\d+ [^\r\n]* guarantee=exact\r?\n", out) is not None,
            f"{label}: {mode} invalidated {out[-800:]!r}",
        )
    # A register load of SS is emulated, so the cpuid after it is answered.
    require(b"GUARD STEP MOVSS REG " + ebx in out, f"{label}: movss-reg {out[-800:]!r}")
    for mode, why, ending in (
        ("movss-cpuid", b"mov-ss-shadow", b"reason=exit"),
        ("tf", b"program-trap-flag", b"reason=fault detail=trap"),
        # A return the CPU refuses: left to the CPU, whose #GP ends it.
        ("iret-null-ss", b"iret-form", b"reason=fault"),
        # A pushf stepping cannot write in one piece runs natively.
        ("pushf-straddle", b"emulation-fallback", b"reason=exit"),
    ):
        out = run(s, f"run --record /work/bin/step.elf {mode}")
        require(
            b"guarantee=invalidated invalidated=" + why in out and ending in out,
            f"{label}: {mode} {out[-800:]!r}",
        )
        ident = re.search(rb"EIDOLON_RECORDING id=(\d+) ", out)
        assert ident is not None
        _, replay_out = replay(s, ident.group(1).decode())
        require(
            b"EIDOLON_REPLAY_ENVIRONMENT reason=log-invalidated" in replay_out
            and b"EIDOLON_REPLAY_MATCHED" not in replay_out,
            f"{label}: {mode}: an invalidated recording replayed as exact {replay_out[-800:]!r}",
        )
    # The program's own int1 on a stepped page is its #DB, not a step trap
    # whose DR6.BS was lost: it ends the program.
    out = run(s, "run --cpu exact /work/bin/step.elf int1")
    require(
        b"reason=fault detail=trap" in out
        and b"GUARD STEP INT1 RAN" not in out
        and b"step-dr6-lost=" not in out,
        f"{label}: int1 {out[-800:]!r}",
    )
    # Executable memory is fixed: code is never writable, data never executable.
    out = run(s, "run /work/bin/step.elf write-text")
    require(
        re.search(rb"EIDOLON_GUEST_REVOKED fault=0e error=0007 ", out) is not None
        and b"TEXT WRITTEN" not in out,
        f"{label}: code was writable {out[-800:]!r}",
    )
    out = run(s, "run --memory 65536 /work/bin/step.elf exec-data")
    require(
        re.search(rb"EIDOLON_GUEST_REVOKED fault=0e error=0015 rip=0000000060800000", out)
        is not None
        and b"DATA RAN" not in out,
        f"{label}: mapped memory was executable {out[-800:]!r}",
    )
    print(
        f"R4.4 {label}: stepping answers on stepped pages, after iretq, across pages and "
        "into them; pushf never shows TF and popf matches the CPU; recordings are exact "
        "and replay; a cpuid in a load of SS's shadow, a program's own TF, an iretq "
        "stepping leaves to the CPU and an emulation that fell back to the CPU invalidate "
        "the recording, and its replay claims nothing after the mark; code is never "
        "writable and data never executable; no stepped page was ever executable at a stop "
        "PASS",
        flush=True,
    )


def profile(
    args: argparse.Namespace,
    code: Path,
    variables: Path,
    cpu: str,
    image: str,
) -> Boot:
    ns = argparse.Namespace(
        **vars(args),
        cpu=cpu,
        smp=2,
        memory=512,
        image=image,
        selector=image,
        fixtures=False,
    )
    images = {p: (args.build_dir / "guest" / f).read_bytes() for p, f in FIXTURES.items()}
    label = f"{cpu} {image}"
    with tempfile.TemporaryDirectory(prefix="eidolon-r4-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, images, stable_ids=True))
        with boot(ns, code, variables, root / "vm", disk, 512, f"r4-{cpu}") as s:
            boot_log = bytes(s.log)
            booted = PROFILE.search(boot_log)
            contract = CONTRACT.search(boot_log)
            scan_line = SCAN.search(boot_log)
            require(
                booted is not None and contract is not None and scan_line is not None,
                f"{label}: no profile, contract or scan line",
            )
            assert booted is not None and contract is not None and scan_line is not None
            cr4, xcr0 = int(contract.group(1), 16), int(contract.group(2), 16)
            offered, via, trap = contract.group(3), contract.group(4), contract.group(5).decode()
            faults = trap == "fault"
            require(not faults or offered == b"1", f"{label}: cpuid faults where it is not offered")
            require(
                faults == (offered == b"1" and image == DEFAULT),
                f"{label}: cpuid_trap={trap} with cpuid_fault={offered.decode()}",
            )
            require((via is not None) == (offered == b"1"), f"{label}: cpuid_fault_via={via!r}")
            if args.require_fault and image == DEFAULT:
                require(
                    faults,
                    f"{label}: cpuid_trap={trap} cpuid_fault={offered.decode()}: the faulting "
                    "path is required and this machine did not turn it on; a guard pass "
                    "does not count",
                )
            scanned = frozenset(c for c in scan_line.group(1).decode().split(",") if c != "none")
            classes(s, images, faults, scanned)

            # The CPU's own leaves, from the boot (no program can read them:
            # every start is mediated).
            native = native_leaves(boot_log)
            require(native[1][1] >> 24 == 0, f"{label}: the boot processor's APIC ID")
            # Five cpuids: overflow for the guard, so in the virtual mode the
            # page is stepped; under faulting the image is clean and the
            # fault answers it. Either way the program sees the profile.
            over_out = run(s, "run /work/bin/overflow.elf cpuid", b"GUARD DONE")
            over = leaves(over_out)
            boot_core = run(s, "run /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            virtual = leaves(boot_core)
            want = expected(native, cr4, xcr0)
            require(virtual == want, f"{label}: profile {virtual} != {want}")
            require(over == virtual, f"{label}: the five cpuids {over} != the profile")
            # Which path answered, and only it.
            answered_by = "fault" if faults else "guard"
            counts = mediated(boot_core)
            require(
                counts.get(answered_by, 0) > 0 and set(counts) == {answered_by},
                f"{label}: cpuid.elf mediated {counts}, expected only {answered_by}",
            )
            over_by = "fault" if faults else "step"
            over_counts = mediated(over_out)
            require(
                over_counts.get(over_by, 0) > 0 and set(over_counts) == {over_by},
                f"{label}: overflow.elf mediated {over_counts}, expected only {over_by}",
            )
            # One contract (R4.4): the same program sees the same CPU in every
            # mode that promises the profile, recorded or not.
            outputs = {
                mode: re.findall(
                    rb"GUARD [^\r\n]*",
                    run(s, f"run {flag} /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE"),
                )
                for mode, flag in (
                    ("virtual", "--cpu virtual"),
                    ("exact", "--cpu exact"),
                    ("record", "--record"),
                )
            }
            outputs["default"] = re.findall(rb"GUARD [^\r\n]*", boot_core)
            require(
                len({tuple(v) for v in outputs.values()}) == 1,
                f"{label}: modes see different CPUs {outputs!r}",
            )
            # The native CPU only when asked, said so, and never recorded.
            native_out = run(s, "run --cpu native /work/bin/cpuid.elf cpuid", b"GUARD DONE")
            require(
                b" cpu=native\r" in native_out
                and leaves(native_out)
                == {k: v for k, v in native.items() if k in leaves(native_out)}
                and mediated(native_out) == {},
                f"{label}: the native CPU mode {native_out[-1500:]!r}",
            )
            refused = run_refused(s, "run --cpu native --record /work/bin/cpuid.elf cpuid")
            require(
                b"EIDOLON_LAUNCH_REFUSED reason=record-needs-virtual-cpu" in refused,
                f"{label}: native and recorded {refused[-600:]!r}",
            )
            ap = run(s, "run --ap 1 /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            require(
                leaves(ap) == virtual and b"EIDOLON_NATIVE_AP_EXEC slot=01" in ap,
                f"{label}: the profile differs on an application processor {ap[-1500:]!r}",
            )
            vendor = re.search(rb"GUARD CPUID vendor=(.{12})\r?\n", boot_core)
            require(vendor is not None, f"{label}: no vendor")
            assert vendor is not None
            require(
                b"GUARD HIDDEN MOV 00c3a20f" in boot_core
                and b"GUARD HIDDEN JUMP vendor=" + vendor.group(1) in boot_core,
                f"{label}: the hidden start {boot_core[-800:]!r}",
            )

            # Absent from the profile: mediated where this machine scans the
            # class; otherwise the CPU's own outcome, reported the same way
            # where it is #UD. TCG executes C7 F8 (xbegin) as a mov (QEMU
            # has no XBEGIN decoder), so there it runs on to xend's #UD.
            for path, mode, cls in (
                ("/work/bin/rand.elf", "rdrand", "rdrand"),
                ("/work/bin/rand.elf", "rdseed", "rdseed"),
                ("/work/bin/tsx.elf", "xbegin", "xbegin"),
                ("/work/bin/tsx.elf", "rdpid", "rdseed"),
                ("/work/bin/manyrand.elf", "rdrand", "rdrand"),
            ):
                out = run(s, f"run {path} {mode}")
                if cls in scanned or mode != "xbegin":
                    require(
                        b"reason=fault detail=invalid-instruction" in out
                        and re.search(rb"GUARD [A-Z]+ RAN [0-9a-f]", out) is None,
                        f"{label} {path} {mode}: {out[-800:]!r}",
                    )
                else:
                    require(b"reason=fault" in out, f"{label} {path} {mode}: {out[-800:]!r}")

            # A program can suppress its own breakpoint (docs/native-replay.md,
            # "What the guard does not promise"), not a fault or a step. Under
            # TCG the guard's result is fixed; elsewhere it is reported.
            out = run(s, "run --ap 1 /work/bin/cpuid.elf rf-escape ss-escape", b"GUARD DONE")
            escapes = dict(re.findall(rb"GUARD ESCAPE (rf|ss)-escape (trapped|escaped)", out))
            require(set(escapes) == {b"rf", b"ss"}, f"{label}: escape probes {out[-800:]!r}")
            if faults:
                require(
                    escapes == {b"rf": b"trapped", b"ss": b"trapped"},
                    f"{label}: a faulting cpuid escaped {escapes!r}",
                )
            elif args.accel == "tcg":
                require(
                    escapes == ESCAPES,
                    f"{label}: escapes {escapes!r}, expected {ESCAPES!r}; update the plan",
                )
            shown = " ".join(f"{k.decode()}={v.decode()}" for k, v in sorted(escapes.items()))
            out = run(
                s, "run --cpu exact --ap 1 /work/bin/cpuid.elf rf-escape ss-escape", b"GUARD DONE"
            )
            stepped = dict(re.findall(rb"GUARD ESCAPE (rf|ss)-escape (trapped|escaped)", out))
            require(
                stepped == {b"rf": b"trapped", b"ss": b"trapped"},
                f"{label}: a stepped cpuid escaped {stepped!r} {out[-800:]!r}",
            )
            print(
                f"R4 {label}: cpuid_trap={trap}; cpuid.elf "
                f"mediated-{answered_by}={counts[answered_by]}; escapes {shown}, stepped "
                "rf=trapped ss=trapped",
                flush=True,
            )

            # XCR0 as the profile promises; any other index is absent.
            out = run(s, "run /work/bin/rand.elf xgetbv0 xgetbv1")
            got = re.search(rb"GUARD XGETBV0 ([0-9a-f]{16})\r?\n", out)
            require(
                (got is not None and int(got.group(1), 16) == xcr0) == bool(cr4 & OSXSAVE),
                f"{label}: xgetbv(0) {out[-800:]!r}",
            )
            require(
                b"detail=invalid-instruction" in out and b"GUARD XGETBV1 RAN 0" not in out,
                f"{label}: xgetbv(1) {out[-800:]!r}",
            )

            out = run(s, "run --ap 1 /work/bin/launch.elf which-cpu", b"LAUNCH LOCAL APIC")
            require(
                b"LAUNCH LOCAL APIC 0\r" in out and b"EIDOLON_NATIVE_AP_EXEC slot=01" in out,
                f"{label}: which-cpu on an application processor {out[-800:]!r}",
            )

            fault_bit = MEDIATION_FAULT if faults else 0

            def header_for(path: str) -> tuple[int, str, int, int]:
                """A recording's header: always exact (R4.4), stepped where the
                image has starts this machine scans."""
                o = scan(images[path], faults, scanned)
                k = {"clean": 0, "guarded": 1, "overflow": 2}[o.kind]
                return (k, "exact", fault_bit | (MEDIATION_STEP if k else 0), min(len(o.starts), 5))

            log = check_recording(
                s,
                f"{label} cpuid",
                "run --record /work/bin/cpuid.elf cpuid hidden",
                booted,
                header_for("/work/bin/cpuid.elf"),
            )
            h = log.header
            require(
                h.profile_id[:16].hex().encode() == booted.group(2)
                and h.profile is not None
                and len(h.profile.leaves) == int(booted.group(1), 16)
                and (h.profile.xcr0, h.profile.cr4) == (xcr0, cr4)
                and all(h.profile.answer(k, 0) == v for k, v in virtual.items()),
                f"{label}: recorded profile {h.profile}",
            )
            for path, mode in (
                ("/work/bin/overflow.elf", " cpuid"),
                ("/work/bin/manyrand.elf", ""),
                ("/work/bin/clean.elf", ""),
            ):
                check_recording(
                    s, f"{label} {path}", f"run --record {path}{mode}", booted, header_for(path)
                )
            stepping(s, label, faults, booted, vendor.group(1), virtual)
            require(b"step-unsealed=" not in s.log, f"{label}: a stepped page was executable")
    print(
        f"R4 {label} (cpuid_trap={trap}): classes match the independent scan; cpuid "
        "answers the virtual profile on both cores; the hidden start is caught only when "
        "reached; rdrand, rdseed, xbegin, rdpid end invalid; which-cpu reads 0; the "
        "profile is consistent with XCR0, carried whole in each recording with its id, "
        "guarantee and mediation, and served in replay; overflow images are stepped and "
        "recorded exactly; the guard's and stepping's recordings match PASS",
        flush=True,
    )
    return Boot(trap, native, virtual, booted.group(2))


INJECT = "guest-native-smp-inject"


def inject(args: argparse.Namespace, code: Path, variables: Path, cpu: str) -> None:
    """Fault injection (R4.4): the inject kernel loses the revoke of the first
    stepped instruction's page in each launch. The sealed check must
    invalidate the recording (unsealed), count it, and seal the page again,
    so the program still sees the virtual CPU."""
    ns = argparse.Namespace(
        **vars(args), cpu=cpu, smp=2, memory=512, image=INJECT, selector=INJECT, fixtures=False
    )
    images = {p: (args.build_dir / "guest" / f).read_bytes() for p, f in FIXTURES.items()}
    with tempfile.TemporaryDirectory(prefix="eidolon-r44i-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, images, stable_ids=True))
        with boot(ns, code, variables, root / "vm", disk, 512, f"r44i-{cpu}") as s:
            plain = run(s, "run --cpu exact /work/bin/cpuid.elf cpuid", b"GUARD DONE")
            want = leaves(plain)
            out = run(s, "run --record /work/bin/step.elf cpuid cpuid", b"GUARD DONE")
            require(
                b"guarantee=invalidated invalidated=unsealed" in out
                and re.search(rb"EIDOLON_LAUNCH_END [^\r\n]* step-unsealed=1", out) is not None
                and b"reason=exit" in out,
                f"{cpu} inject: unsealed {out[-1500:]!r}",
            )
            ebx = f"{want[0][1]:08x}".encode()
            # Both cpuids answered by stepping: a page left executable
            # would have run them unmediated (leaf 0's ebx alone cannot
            # tell: it is the CPU's own).
            require(
                out.count(b"GUARD STEP CPUID " + ebx) == 2 and mediated(out) == {"step": 2},
                f"{cpu} inject: the virtual CPU after the reseal {out[-1500:]!r}",
            )
            ident = re.search(rb"EIDOLON_RECORDING id=(\d+) ", out)
            assert ident is not None
            _, replay_out = replay(s, ident.group(1).decode())
            require(
                b"EIDOLON_REPLAY_ENVIRONMENT reason=log-invalidated" in replay_out
                and b"EIDOLON_REPLAY_MATCHED" not in replay_out,
                f"{cpu} inject: replayed as exact {replay_out[-800:]!r}",
            )
    print(
        f"R4.4 {cpu} {INJECT}: a lost revoke invalidates the recording (unsealed), is "
        "counted, and the page is sealed again: both cpuids answered the profile; its "
        "replay claims nothing after the mark PASS",
        flush=True,
    )


def thread_answer(work: int) -> bytes:
    """The threads fixture's answer when each thread's work returns
    work + its index (guard_fixture.c, thread_body)."""
    out: list[str] = []
    for i in (0, 1):
        x = 0
        for _ in range(400):
            x = ((work + i) ^ (x >> 1)) & 0xFFFFFFFF
        out.append(f"{x | 1:08x}")
    return " ".join(out).encode()


def concurrency(args: argparse.Namespace, code: Path, variables: Path, cpu: str) -> None:
    """R4.4's restriction: a stepped sandbox runs one thread at a time. Two
    threads that wait for each other run at once in a clean image (within
    three tries) and never in a stepped one (five), which still finishes
    with the same answer."""
    ns = argparse.Namespace(
        **vars(args), cpu=cpu, smp=4, memory=512, image=DEFAULT, selector=DEFAULT, fixtures=False
    )
    images = {p: (args.build_dir / "guest" / f).read_bytes() for p, f in FIXTURES.items()}
    with tempfile.TemporaryDirectory(prefix="eidolon-r44-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, images, stable_ids=True))
        with boot(ns, code, variables, root / "vm", disk, 512, f"r44-{cpu}") as s:
            s.command("pool dedicated 1 6 isolated", TOP, b"EIDOLON_POOL_CHANGED dedicated")
            command = "run --pool 1 --grant threads --time 20000 {}/work/bin/{} threads"
            # The clean image's work is a constant ("Genu"); the stepped
            # image's is leaf 0's EBX from the virtual profile, which is the
            # host's vendor (under KVM, QEMU keeps the host's vendor even for
            # a named model such as Haswell). Each must match its own model.
            vendor = run(s, "run --cpu exact /work/bin/step.elf cpuid", b"GUARD DONE")
            ebx = re.search(rb"GUARD STEP CPUID ([0-9a-f]{8})", vendor)
            require(ebx is not None, f"{cpu}: no vendor {vendor[-800:]!r}")
            assert ebx is not None
            want_clean = thread_answer(0x756E6547)
            want_step = thread_answer(int(ebx.group(1), 16))
            answers: set[bytes] = set()
            for attempt in range(3):
                out = run(s, command.format("", "clean.elf"), b"GUARD DONE")
                answer = re.search(rb"GUARD THREADS ([0-9a-f]{8} [0-9a-f]{8})", out)
                require(answer is not None, f"{cpu}: clean threads {out[-800:]!r}")
                assert answer is not None
                require(
                    answer.group(1) == want_clean,
                    f"{cpu}: clean threads answered {answer.group(1)!r}, not {want_clean!r}",
                )
                if b"parallel-threads=1" in out:
                    break
            else:
                require(False, f"{cpu}: clean threads never ran at once in three tries")
            for attempt in range(5):
                out = run(s, command.format("--cpu exact ", "step.elf"), b"GUARD DONE")
                answer = re.search(rb"GUARD THREADS ([0-9a-f]{8} [0-9a-f]{8})", out)
                require(
                    answer is not None and b"reason=exit" in out and b"mediated-step=" in out,
                    f"{cpu}: stepped threads {out[-800:]!r}",
                )
                assert answer is not None
                answers.add(answer.group(1))
                require(
                    b"parallel-threads=1" not in out,
                    f"{cpu}: a stepped sandbox ran two threads at once",
                )
            require(
                answers == {want_step},
                f"{cpu}: stepped threads answered {answers!r}, not {want_step!r}",
            )
            require(b"step-unsealed=" not in s.log, f"{cpu}: a stepped page was executable")
    print(
        f"R4.4 {cpu} smp=4: two threads ran at once in a clean image and never in a stepped "
        "one, which finished with the answer its profile gives; no stepped page was executable at a stop "
        "PASS",
        flush=True,
    )


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--cpu", action="append", help="a QEMU CPU model; default max, Haswell, Nehalem")
    p.add_argument("--accel", default="tcg", choices=("tcg", "kvm"))
    p.add_argument(
        "--both",
        action="store_true",
        help="boot the guard-only kernel first, then the default one, and compare",
    )
    p.add_argument(
        "--inject",
        action="store_true",
        help="also boot the fault-injection kernel (R4.4's unsealed path)",
    )
    p.add_argument(
        "--require-fault",
        action="store_true",
        help="fail unless the default kernel turned CPUID faulting on and it answered cpuid",
    )
    args = p.parse_args()
    cpus = args.cpu or ["max", "Haswell", "Nehalem"]
    both, injecting = args.both, args.inject
    del args.cpu, args.both, args.inject
    code, variables = firmware()
    for cpu in cpus:
        if cpu in ("Haswell", "host"):
            concurrency(args, code, variables, cpu)
            if injecting:
                inject(args, code, variables, cpu)
        if not both:
            profile(args, code, variables, cpu, DEFAULT)
            continue
        guard = profile(args, code, variables, cpu, GUARD_ONLY)
        default = profile(args, code, variables, cpu, DEFAULT)
        require(
            guard.trap == "guard"
            and default.virtual == guard.virtual
            and default.profile_id == guard.profile_id,
            f"{cpu}: the two ways differ: ids {guard.profile_id!r} {default.profile_id!r}",
        )
        print(
            f"R4.3 {cpu}: cpuid_trap=guard and cpuid_trap={default.trap} give the same "
            f"profile {default.profile_id.decode()} and the same answers PASS",
            flush=True,
        )


if __name__ == "__main__":
    main()
