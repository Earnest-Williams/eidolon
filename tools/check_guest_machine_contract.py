#!/usr/bin/env python3
"""L7: what ring 3 sees of the machine (replay R0) and its vector state.

On Q35 CPU profiles with and without UMIP, XSAVE and AVX, and with one and
two virtual CPUs:
- every core shows the same ring-3 control bits, read back (F4);
- rdtsc and rdtscp fault and are emulated: a count of the thread's
  readings without the clock grant, monotonic nanoseconds with it (F1);
- sgdt traps in ring 3 where the CPU has UMIP (F3);
- data-segment selectors stay with their thread (F2);
- thread numbers count within a sandbox (F6);
- all sixteen YMM registers survive while another sandbox uses them on
  the same core (XSAVE per thread).
"""
import argparse
import os
from pathlib import Path
import re
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROGRAM = "/work/bin/probe.elf"
# CR4 bits ring 3 can observe; the contract sets TSD, OSFXSR, OSXMMEXCPT,
# and UMIP and OSXSAVE where present.
TSD, OSFXSR, OSXMMEXCPT, UMIP, OSXSAVE = 1 << 2, 1 << 9, 1 << 10, 1 << 11, 1 << 18


def finished(s, marker):
    """Wait for a background program's own line and its end line."""
    at = len(s.log)
    s.wait(marker)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_END")


def lines(s, at, prefix, count):
    """Wait until count whole lines starting with prefix follow at; the
    other program's output can split a line."""
    pattern = re.compile(re.escape(prefix) + rb"[ A-Z0-9]*\r\n")
    while len(pattern.findall(bytes(s.log[at:]))) < count:
        s.wait(b"\n")
    return bytes(s.log[at:])


def run(s, command, *markers):
    at = len(s.log)
    s.command(command, TOP)
    for marker in markers:
        if marker not in s.log[at:]:
            s.wait(marker)
    if b"EIDOLON_LAUNCH_END" not in s.log[at:]:
        s.wait(b"EIDOLON_LAUNCH_END")
    return bytes(s.log[at:])


def profile(args, code, variables, cpu, smp, want_umip, want_xsave, want_avx):
    args = argparse.Namespace(**vars(args), cpu=cpu, smp=smp, image="guest-native-smp-probe",
                              selector="guest-native-smp-probe", fixtures=False)
    program = (args.build_dir / "guest/launch-user.elf").read_bytes()
    with tempfile.TemporaryDirectory(prefix="eidolon-l7-") as tmp:
        root = Path(tmp)
        disk = root / "state.raw"
        disk.write_bytes(build_image(192, {PROGRAM: program}, stable_ids=True))
        with boot(args, code, variables, root / "vm", disk, 512, f"l7-{cpu}-{smp}") as s:
            m = re.search(rb"EIDOLON_MACHINE_CONTRACT cr0=([0-9a-f]+) cr4=([0-9a-f]+) "
                          rb"xcr0=([0-9a-f]+) efer=([0-9a-f]+) cpuid_fault=(0|1|unknown)"
                          rb"(?: cpuid_fault_via=(?:misc-features|hwcr))?(?: cpuid_trap=(?:fault|guard))?\r?\n", s.log)
            require(m is not None, f"{cpu}: no contract line")
            cr0, cr4, xcr0, efer = (int(x, 16) for x in m.groups()[:4])
            print(f"L7 {cpu} smp={smp}: CPUID faulting {m.group(5).decode()}", flush=True)
            expect = TSD | OSFXSR | OSXMMEXCPT | (UMIP if want_umip else 0) | (OSXSAVE if want_xsave else 0)
            require(cr4 == expect, f"{cpu}: cr4 {cr4:#x}, expected {expect:#x}")
            require(cr0 == 0x22 and efer == 0x800, f"{cpu}: cr0 {cr0:#x} efer {efer:#x}")
            require(xcr0 == ((7 if want_avx else 3) if want_xsave else 0), f"{cpu}: xcr0 {xcr0:#x}")

            out = run(s, f"run {PROGRAM} counter", b"LAUNCH COUNTER")
            require(b"LAUNCH COUNTER 1 2 3 4 AUX 0" in out, f"{cpu}: counter without clock {out!r}")
            out = run(s, f"run --grant clock {PROGRAM} counter", b"LAUNCH COUNTER")
            values = [int(v) for v in re.search(rb"LAUNCH COUNTER (\d+) (\d+) (\d+) (\d+)", out).groups()]
            require(values == sorted(values) and values[0] > 1000000 and len(set(values)) == 4,
                    f"{cpu}: counter with clock {values}")

            out = run(s, f"run {PROGRAM} sgdt")
            if want_umip:
                require(b"EIDOLON_GUEST_REVOKED fault=0d" in out and b"LAUNCH SGDT RAN" not in out,
                        f"{cpu}: sgdt did not trap {out!r}")
            else:
                require(b"LAUNCH SGDT RAN" in out, f"{cpu}: sgdt without UMIP {out!r}")

            out = run(s, f"run {PROGRAM} rdpmc")
            require(b"EIDOLON_GUEST_REVOKED fault=0d" in out and b"LAUNCH RDPMC RAN" not in out,
                    f"{cpu}: rdpmc did not trap {out!r}")

            out = run(s, f"run --grant threads --memory 8388608 {PROGRAM} thread-number", b"THREAD NUMBER")
            require(b"LAUNCH THREAD NUMBER 1\r" in out, f"{cpu}: first thread {out!r}")
            out = run(s, f"run --grant threads --memory 8388608 {PROGRAM} thread-number", b"THREAD NUMBER")
            require(b"LAUNCH THREAD NUMBER 1\r" in out, f"{cpu}: thread numbers are not per sandbox {out!r}")

            # Both on the boot processor: each program's slice is the
            # other's yield.
            at = len(s.log)
            s.command(f"run --time 20000 {PROGRAM} segment-hold", TOP)
            s.command(f"run {PROGRAM} segment-read", TOP)
            log = lines(s, at, b"LAUNCH SEGMENT", 2)
            require(b"LAUNCH SEGMENTS 0 0 0 0" in log, f"{cpu}: a selector passed between sandboxes {log!r}")
            require(b"LAUNCH SEGMENT KEPT" in log, f"{cpu}: a thread lost its selector {log!r}")
            while log.count(b"EIDOLON_LAUNCH_END") < 2:
                s.wait(b"EIDOLON_LAUNCH_END")
                log = bytes(s.log[at:])

            at = len(s.log)
            s.command(f"run --time 20000 {PROGRAM} ymm-b", TOP)
            s.command(f"run --time 20000 {PROGRAM} ymm-a", TOP)
            log = lines(s, at, b"LAUNCH YMM", 2)
            if want_avx:
                require(log.count(b"LAUNCH YMM KEPT") == 2, f"{cpu}: YMM state lost {log!r}")
            else:
                require(log.count(b"LAUNCH YMM UNAVAILABLE") == 2, f"{cpu}: AVX offered {log!r}")
            while log.count(b"EIDOLON_LAUNCH_END") < 2:
                s.wait(b"EIDOLON_LAUNCH_END")
                log = bytes(s.log[at:])

            for slot in range(1, smp):
                # A program on each application processor: the core applies
                # and reports the same contract, and reads are emulated.
                out = run(s, f"run --ap {slot} {PROGRAM} counter", b"LAUNCH COUNTER")
                line = re.search(rb"EIDOLON_AP_CONTRACT slot=%02x match cr4=([0-9a-f]+) xcr0=([0-9a-f]+)" % slot,
                                 bytes(s.log))
                require(line is not None, f"{cpu}: AP {slot} contract {s.log[-3000:]!r}")
                require((int(line.group(1), 16), int(line.group(2), 16)) == (cr4, xcr0),
                        f"{cpu}: AP {slot} reports {line.group(0)!r}, boot core cr4={cr4:#x} xcr0={xcr0:#x}")
                require(b"LAUNCH COUNTER 1 2 3 4 AUX 0" in out, f"{cpu}: counter on AP {slot} {out!r}")
                out = run(s, f"run --ap {slot} {PROGRAM} sgdt")
                require((b"fault=0d" in out) == want_umip, f"{cpu}: sgdt on AP {slot} {out!r}")
                out = run(s, f"run --ap {slot} {PROGRAM} rdpmc")
                require(b"fault=0d" in out and b"LAUNCH RDPMC RAN" not in out, f"{cpu}: rdpmc on AP {slot} {out!r}")
    print(f"L7 {cpu} smp={smp}: cr4={cr4:#x} xcr0={xcr0:#x}; counter reads emulated, "
          f"rdpmc traps, sgdt {'traps' if want_umip else 'runs (no UMIP)'}, "
          f"{'the same contract on every core, ' if smp > 1 else ''}selectors and "
          f"{'YMM' if want_avx else 'XMM'} state stay with their thread, thread numbers per sandbox PASS",
          flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--profile", choices=("max", "haswell", "nehalem", "all"), default="all")
    args = p.parse_args()
    code, variables = firmware()
    base = argparse.Namespace(machine=args.machine, build_dir=args.build_dir, qemu=args.qemu, memory=512)
    profiles = {
        "max": [("max", 1, True, True, True), ("max", 2, True, True, True), ("max", 4, True, True, True)],
        "haswell": [("Haswell", 1, False, True, True)],
        "nehalem": [("Nehalem", 1, False, False, False)],
    }
    chosen = [x for k, v in profiles.items() if args.profile in (k, "all") for x in v]
    for cpu, smp, umip, xsave, avx in chosen:
        profile(base, code, variables, cpu, smp, umip, xsave, avx)


if __name__ == "__main__":
    main()
