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
  application processor; where the guard overflows, cpuid runs natively;
- a cpuid start hidden inside a mov's immediate is not caught when the mov
  runs and is caught when a jump lands on it;
- rdrand, rdseed, xbegin and rdpid end the program as invalid instructions,
  whatever the CPU model offers;
- the launch fixture's which-cpu reads APIC ID 0 on an application processor;
- the profile is consistent with the machine contract (XSAVE and the AVX
  family only with the XCR0 that enables them; leaf 0xD reports that XCR0),
  and xgetbv(0) answers that XCR0 while xgetbv(1) ends the program;
- the boot reports the profile's id, and a recording carries the whole
  profile, its id, its guarantee and its mediation: exact for a clean
  image, conditional for a guarded one; an overflow image runs but is not
  recorded; where cpuid faults, five cpuids are a clean image and recorded
  exactly, and neither way to suppress a breakpoint lets cpuid through;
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
from replay_log import MEDIATION_FAULT, MEDIATION_GUARD, MEDIATION_STEP  # noqa: E402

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


def classes(s: Any, images: dict[str, bytes], faults: bool) -> None:
    for path, image in images.items():
        out = run(s, f"run {path}")
        m = BEGIN.search(out)
        if m is None or m.group(1).decode() != path:
            raise RuntimeError(f"{path}: {out[-800:]!r}")
        oracle = scan(image, faults)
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
        s, "run --step /work/bin/step.elf cpuid pushf popf iret split straddle", b"GUARD DONE"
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
        "and replay; a cpuid in a load of SS's shadow and a program's own TF invalidate "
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
            require(
                booted is not None and contract is not None, f"{label}: no profile or contract line"
            )
            assert booted is not None and contract is not None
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
            classes(s, images, faults)

            # The CPU's own leaves, from the boot (no program can read them:
            # every start is mediated).
            native = native_leaves(boot_log)
            require(native[1][1] >> 24 == 0, f"{label}: the boot processor's APIC ID")
            # Five cpuids: overflow for the guard, so unrecorded it runs
            # unmediated; under faulting the image is clean and the fault
            # answers it.
            over_out = run(s, "run /work/bin/overflow.elf cpuid", b"GUARD DONE")
            over = leaves(over_out)
            boot_core = run(s, "run /work/bin/cpuid.elf cpuid hidden", b"GUARD DONE")
            virtual = leaves(boot_core)
            want = expected(native, cr4, xcr0)
            require(virtual == want, f"{label}: profile {virtual} != {want}")
            require(
                over == (virtual if faults else native),
                f"{label}: the five cpuids {over} (faulting: {faults})",
            )
            # Which path answered, and only it.
            answered_by = "fault" if faults else "guard"
            counts = mediated(boot_core)
            require(
                counts.get(answered_by, 0) > 0 and set(counts) == {answered_by},
                f"{label}: cpuid.elf mediated {counts}, expected only {answered_by}",
            )
            over_counts = mediated(over_out)
            require(
                over_counts == ({"fault": over_counts.get("fault", 0)} if faults else {})
                and (not faults or over_counts["fault"] > 0),
                f"{label}: overflow.elf mediated {over_counts}",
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

            for path, mode in (
                ("/work/bin/rand.elf", "rdrand"),
                ("/work/bin/rand.elf", "rdseed"),
                ("/work/bin/tsx.elf", "xbegin"),
                ("/work/bin/tsx.elf", "rdpid"),
                ("--step /work/bin/manyrand.elf", "rdrand"),
            ):
                out = run(s, f"run {path} {mode}")
                require(
                    b"reason=fault detail=invalid-instruction" in out
                    and re.search(rb"GUARD [A-Z]+ RAN [0-9a-f]", out) is None,
                    f"{label} {path} {mode}: {out[-800:]!r}",
                )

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
            out = run(s, "run --step --ap 1 /work/bin/cpuid.elf rf-escape ss-escape", b"GUARD DONE")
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
            cpuid_class = 0 if faults else 1
            log = check_recording(
                s,
                f"{label} cpuid",
                "run --record /work/bin/cpuid.elf cpuid hidden",
                booted,
                (
                    cpuid_class,
                    "exact" if faults else "conditional",
                    fault_bit | (0 if faults else MEDIATION_GUARD),
                    0 if faults else 4,
                ),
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
            # The same program, stepped: an exact recording with the same
            # entries as the guard's. The mechanism is not in what is logged.
            stepped_log = check_recording(
                s,
                f"{label} cpuid stepped",
                "run --record --step /work/bin/cpuid.elf cpuid hidden",
                booted,
                (
                    cpuid_class,
                    "exact",
                    fault_bit | (0 if faults else MEDIATION_STEP),
                    0 if faults else 4,
                ),
            )
            require(
                entries_of(stepped_log) == entries_of(log),
                f"{label}: the guard's and stepping's recordings differ",
            )
            # Overflow images are recorded exactly: stepped, or (five
            # cpuids where cpuid faults) clean.
            check_recording(
                s,
                f"{label} five cpuids",
                "run --record /work/bin/overflow.elf cpuid",
                booted,
                (0, "exact", fault_bit, 0) if faults else (2, "exact", MEDIATION_STEP, 5),
            )
            check_recording(
                s,
                f"{label} five rdrands",
                "run --record /work/bin/manyrand.elf",
                booted,
                (2, "exact", fault_bit | MEDIATION_STEP, 5),
            )
            check_recording(
                s,
                f"{label} clean",
                "run --record /work/bin/clean.elf",
                booted,
                (0, "exact", fault_bit, 0),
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
            answers: set[bytes] = set()
            for attempt in range(3):
                out = run(s, command.format("", "clean.elf"), b"GUARD DONE")
                answer = re.search(rb"GUARD THREADS ([0-9a-f]{8} [0-9a-f]{8})", out)
                require(answer is not None, f"{cpu}: clean threads {out[-800:]!r}")
                assert answer is not None
                answers.add(answer.group(1))
                if b"parallel-threads=1" in out:
                    break
            else:
                require(False, f"{cpu}: clean threads never ran at once in three tries")
            for attempt in range(5):
                out = run(s, command.format("--step ", "step.elf"), b"GUARD DONE")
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
            require(len(answers) == 1, f"{cpu}: the threads' answers differ {answers!r}")
            require(b"step-unsealed=" not in s.log, f"{cpu}: a stepped page was executable")
    print(
        f"R4.4 {cpu} smp=4: two threads ran at once in a clean image and never in a stepped "
        "one, which finished with the same answer; no stepped page was executable at a stop "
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
        "--require-fault",
        action="store_true",
        help="fail unless the default kernel turned CPUID faulting on and it answered cpuid",
    )
    args = p.parse_args()
    cpus = args.cpu or ["max", "Haswell", "Nehalem"]
    both = args.both
    del args.cpu, args.both
    code, variables = firmware()
    for cpu in cpus:
        if cpu in ("Haswell", "host"):
            concurrency(args, code, variables, cpu)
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
