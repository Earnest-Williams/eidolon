#!/usr/bin/env python3
"""Q35 regression for kernel time, entropy and random-ID volumes (M98).

Covers the boot clock and entropy reports, fixed RTC dates (a leap day, a
date past 2038 and the 1999-2000 boundary), monotonic time against the
host, the Luau os library, a package health check without a clock, CPUs
with RDSEED, RDRAND and neither, and random-ID volumes whose identities
survive reboot and agree with an independent host reading of the disk.
"""

from __future__ import annotations

import argparse
import calendar
import locale
import os
import time
from collections.abc import Callable, Iterator, Sequence
from concurrent.futures import ThreadPoolExecutor
from contextlib import AbstractContextManager, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any, BinaryIO, Protocol, cast

import check_boot
import check_guest_native_source
import check_guest_packages
import check_guest_worker
import check_trial
import inspect_efs
import mkefs


class Session(Protocol):
    log: bytearray
    offset: int

    def wait(self, marker: bytes) -> bytes: ...

    def command(
        self, cmd: str, result: bytes, marker: bytes | None = None
    ) -> bytes: ...


# The shared helpers are untyped; give them the signatures this check uses.
firmware = cast(Callable[[], tuple[Path, Path]], check_boot.firmware)
boot = cast(
    Callable[..., AbstractContextManager[Session]],
    check_guest_worker.boot,
)
require = cast(Callable[[bool, str], None], check_trial.require)
build_image = cast(Callable[..., bytes], mkefs.build_image)
inbox = cast(Callable[..., dict[str, bytes]], check_guest_packages.inbox)
current = cast(
    Callable[[Path], tuple[int, dict[str, dict[str, Any]]]],
    check_guest_packages.current,
)
export = cast(
    Callable[[BinaryIO, dict[str, Any], Path], None],
    inspect_efs.export,
)
TOP: bytes = check_guest_worker.TOP
LUAU: bytes = check_guest_native_source.PROMPT

STRFTIME: str = "%a %A %b %B %c %d %H %I %j %m %M %p %S %U %w %W %x %X %y %Y"
EFS_UNSUPPORTED: str = "0a"
HEX_ID: int = 32


def fields(line: str) -> dict[str, str]:
    """Split 'word key=value key=value' into its key=value pairs."""
    pairs: dict[str, str] = {}
    for token in line.split():
        key, sep, value = token.partition("=")
        if sep:
            pairs[key] = value
    return pairs


def line_starting(out: bytes, prefix: str) -> str:
    for raw in out.decode(errors="replace").splitlines():
        text: str = raw.strip()
        if text.startswith(prefix):
            return text
    raise AssertionError(f"no line starting {prefix!r} in {out[-600:]!r}")


def has_line(out: bytes, prefix: str) -> bool:
    """A protocol marker only counts at the start of a line, after any
    console prompt the resident printed first: ls and find echo committed
    names, which could otherwise contain a marker."""
    for raw in out.decode(errors="replace").splitlines():
        text: str = raw.strip()
        for prompt in (TOP.decode("ascii"), LUAU.decode("ascii")):
            if text.startswith(prompt):
                text = text[len(prompt):].lstrip()
        if text.startswith(prefix):
            return True
    return False


def utc_seconds(stamp: str) -> int:
    parsed: time.struct_time = time.strptime(stamp, "%Y-%m-%dT%H:%M:%SZ")
    return calendar.timegm(parsed)


def luau(s: Session, expression: str) -> str:
    """Print one expression in the Luau REPL and return its single line."""
    out: bytes = s.command(f"print({expression})", LUAU)
    lines: list[str] = [
        ln.strip() for ln in out.decode(errors="replace").splitlines() if ln.strip()
    ]
    require(len(lines) >= 2, f"no Luau output for {expression}: {out!r}")
    return lines[-2]


@contextmanager
def vm(
    args: argparse.Namespace,
    root: Path,
    disk: Path,
    sector: int,
    name: str,
    cpu: str = "Haswell",
    extra: Sequence[str] = (),
) -> Iterator[Session]:
    run: argparse.Namespace = argparse.Namespace(**vars(args))
    run.cpu = cpu
    run.qemu_extra = list(extra)
    code, variables = firmware()
    with boot(run, code, variables, root / name, disk, sector, f"m98-{name}") as s:
        yield s


def boot_log(s: Session) -> bytes:
    return bytes(s.log[: s.offset])


def check_clock_report(s: Session, base: int) -> dict[str, str]:
    clock: str = line_starting(boot_log(s), "EIDOLON_CLOCK")
    info: dict[str, str] = fields(clock)
    hz: int = int(info["tsc_hz"])
    require(10**8 <= hz <= 10**11, f"implausible TSC frequency {clock}")
    require(info["century"] == "rtc", f"Q35 century register ignored: {clock}")
    require(info["century_register"] == "0x32", f"FADT century index not used: {clock}")
    require(info["invariant_tsc"] in ("0", "1"), f"no invariant TSC report: {clock}")
    wall: str = clock.split(" wall=")[1].split()[0]
    unix: int = int(info["unix"])
    require(utc_seconds(wall) == unix, f"civil and Unix wall time disagree: {clock}")
    require(base <= unix <= base + 90, f"wall time {wall} far from RTC base {base}")
    return info


def check_time_command(s: Session) -> None:
    first: str = line_starting(s.command("time", TOP), "time ")
    host_start: float = time.monotonic()
    time.sleep(1.5)
    second: str = line_starting(s.command("time", TOP), "time ")
    host_elapsed: float = time.monotonic() - host_start
    a: dict[str, str] = fields(first)
    b: dict[str, str] = fields(second)
    mono: float = (int(b["monotonic_ns"]) - int(a["monotonic_ns"])) / 1e9
    ratio: float = mono / host_elapsed
    require(
        0.75 <= ratio <= 1.33, f"monotonic {mono:.3f}s over host {host_elapsed:.3f}s"
    )
    wall: int = int(b["unix"]) - int(a["unix"])
    require(abs(wall - mono) <= 1.2, f"wall advanced {wall}s, monotonic {mono:.3f}s")


def check_entropy(s: Session, source: str) -> None:
    report: dict[str, str] = fields(line_starting(boot_log(s), "EIDOLON_ENTROPY"))
    require(
        report == {"source": source, "status": "ok", "samples": "1024"},
        f"boot entropy report {report}",
    )
    one: dict[str, str] = fields(line_starting(s.command("entropy", TOP), "entropy "))
    two: dict[str, str] = fields(line_starting(s.command("entropy", TOP), "entropy "))
    for sample in (one["sample"], two["sample"]):
        require(len(sample) == HEX_ID and int(sample, 16) != 0, f"bad sample {sample}")
    require(one["sample"] != two["sample"], "two entropy samples were equal")
    require(
        int(two["samples"]) == int(one["samples"]) + 8, "one block is eight samples"
    )


def check_luau(s: Session, unix: int) -> None:
    s.command("eid", LUAU)
    now: int = int(luau(s, "os.time()"))
    require(unix <= now <= unix + 30, f"os.time() {now} disagrees with kernel {unix}")
    pair: str = luau(
        s,
        "(function() local t=os.time(); "
        f'return t.."|"..os.date("!{STRFTIME}",t) end)()',
    )
    stamp, _, rendered = pair.partition("|")
    expected: str = time.strftime(STRFTIME, time.gmtime(int(stamp)))
    require(rendered == expected, f"os.date {rendered!r} != {expected!r}")
    require(luau(s, 'os.date("%z %Z %%")') == "+0000 UTC %", "time zone conversions")
    require(
        luau(s, f'os.date("{STRFTIME}",{stamp})==os.date("!{STRFTIME}",{stamp})')
        == "true",
        "local time must be UTC",
    )
    table: str = luau(
        s,
        f'(function() local d=os.date("*t",{stamp}); '
        'return d.year..":"..d.yday..":"..tostring(d.isdst) end)()',
    )
    civil: time.struct_time = time.gmtime(int(stamp))
    require(table == f"{civil.tm_year}:{civil.tm_yday}:false", f"os.date('*t') {table}")
    edges: str = luau(
        s,
        'os.date("!%Y-%m-%d",0), os.date("!%Y-%m-%d",253402300799), '
        'os.date("!%Y",253402300800), os.date("!%Y",-1), os.date("!%Y-%m-%d",-86400)',
    )
    require(
        edges.split() == ["1970-01-01", "9999-12-31", "nil", "nil", "1969-12-31"], edges
    )
    require(
        luau(s, "os.time({year=2040,month=1,day=2,hour=3,min=4,sec=5})")
        == "2209086245",
        "os.time(table) past 2038",
    )
    require(luau(s, "os.difftime(10,4)") == "6", "os.difftime")
    clock: str = luau(
        s,
        "(function() local a=os.clock(); local b=os.clock(); "
        "return a>0 and b>=a end)()",
    )
    require(clock == "true", "os.clock must be monotonic seconds since boot")
    refused: str = luau(s, 'pcall(os.date,"%q")')
    require(
        refused.startswith("false") and "invalid conversion specifier" in refused,
        refused,
    )
    require(luau(s, "math.random(1,6)>=1") == "true", "math.random")
    s.command(":quit", TOP)


def check_health(s: Session) -> None:
    ok: bytes = s.command("install-checked clock 1 os==nil", TOP)
    require(b"EIDOLON_PKG_INSTALLED clock 1" in ok, f"health check saw a clock: {ok!r}")
    refused: bytes = s.command("install-checked clock 2 os~=nil", TOP)
    require(
        b"EIDOLON_PKG_REFUSED health" in refused
        and b"check did not return true" in refused,
        f"health check could read time: {refused!r}",
    )


def clock_profile(args: argparse.Namespace, root: Path) -> str:
    """Leap day, then past 2038, then across the 1999-2000 boundary."""
    seed: dict[str, bytes] = {"/work/seed": b"seed"}
    for version in ("1", "2"):
        seed.update(inbox(version, {"main.luau": b"return {}\n"}, name="clock"))
    disk: Path = root / "clock.raw"
    disk.write_bytes(build_image(224, seed, ["/work"], recycle_pins=True))
    base: int = calendar.timegm((2024, 2, 29, 12, 34, 56))
    with vm(
        args, root, disk, 512, "leap", extra=("-rtc", "base=2024-02-29T12:34:56")
    ) as s:
        info: dict[str, str] = check_clock_report(s, base)
        check_time_command(s)
        check_entropy(s, "rdrand")
        check_luau(s, int(info["unix"]))
        check_health(s)
    past: int = calendar.timegm((2040, 1, 2, 3, 4, 5))
    with vm(
        args, root, disk, 512, "y2040", extra=("-rtc", "base=2040-01-02T03:04:05")
    ) as s:
        info = check_clock_report(s, past)
        require(int(info["unix"]) > 2**31, "wall time past 2038 must not wrap")
        s.command("eid", LUAU)
        require(int(luau(s, "os.time()")) > 2**31, "os.time() past 2038")
        require(luau(s, 'os.date("!%Y")') == "2040", "os.date past 2038")
        s.command(":quit", TOP)
    edge: int = calendar.timegm((1999, 12, 31, 23, 59, 58))
    with vm(
        args, root, disk, 512, "y2000", extra=("-rtc", "base=1999-12-31T23:59:58")
    ) as s:
        info = check_clock_report(s, edge)
    return (
        "fixed RTC dates 2024-02-29, 2040 and 1999-2000 decoded; monotonic tracks "
        "host; Luau os library matches host strftime; health checks have no clock"
    )


def entropy_profile(args: argparse.Namespace, root: Path) -> str:
    """No hardware source: refused, never guessed. RDSEED preferred."""
    disk: Path = root / "plain.raw"
    original: bytes = build_image(224, {"/work/seed": b"seed"})
    disk.write_bytes(original)
    with vm(args, root, disk, 512, "nordrand", cpu="Haswell,-rdrand") as s:
        report: dict[str, str] = fields(line_starting(boot_log(s), "EIDOLON_ENTROPY"))
        require(
            report == {"source": "none", "status": "unavailable", "samples": "0"},
            str(report),
        )
        sample: str = line_starting(s.command("entropy", TOP), "entropy ")
        require(fields(sample).get("sample") == "refused", sample)
        refused: bytes = s.command("namespace enable", TOP)
        require(
            b"EIDOLON_NAMESPACE_REFUSED no-entropy-source" in refused, repr(refused)
        )
        s.command("eid", LUAU)
        require(luau(s, "math.random(1,6)>=1") == "true", "math.random without entropy")
        require(luau(s, "os.time()~=nil") == "true", "clock without entropy")
        s.command(":quit", TOP)
    require(disk.read_bytes() == original, "a refused namespace enable wrote to disk")
    with vm(args, root, disk, 512, "rdseed", cpu="max") as s:
        check_entropy(s, "rdseed")
    return "RDSEED preferred, RDRAND used, no source refused without writing"


def identity(s: Session, path: str) -> str:
    line: str = line_starting(s.command(f"identity {path}", TOP), "identity ")
    parts: list[str] = line.split()
    require(
        len(parts) == 3 and len(parts[2]) == HEX_ID and int(parts[2], 16) != 0, line
    )
    return parts[2]


def write_file(s: Session, name: str, data: str) -> bytes:
    s.command("eid", LUAU)
    out: bytes = s.command(
        "print(pcall(function() fs.begin(); "
        f'fs.write("{name}","{data}"); fs.seal() end))',
        LUAU,
    )
    s.command(":quit", TOP)
    return out


def namespace_profile(args: argparse.Namespace, root: Path, sector: int) -> str:
    disk: Path = root / f"ns-{sector}.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    tag: str = f"ns{sector}"
    with vm(args, root, disk, sector, f"{tag}-enable") as s:
        legacy: str = line_starting(s.command("identity /work/seed", TOP), "identity ")
        require(legacy.endswith(f"refused rc={EFS_UNSUPPORTED}"), legacy)
        listing(s, "ls --ids", "ls --ids /work", "file 4 seed id=unavailable", "entries=1")
        listing(s, "ls --ids work", "ls --ids work refused rc=03")
        enabled: str = line_starting(
            s.command("namespace enable", TOP), "EIDOLON_NAMESPACE_ENABLED"
        )
        info: dict[str, str] = fields(enabled)
        require(
            info.get("mode") == "random128" and info.get("generation") == "0002",
            enabled,
        )
        root_id: str = info["root"]
        require(identity(s, "/") == root_id, "root identity")
        seed_id: str = identity(s, "/work/seed")
        out: bytes = write_file(s, "fresh", "new")
        require(b"true" in out, f"create on a random-ID volume: {out!r}")
        s.command("commit", TOP, b"PUBLISHED generation=0003")
        fresh_id: str = identity(s, "/work/fresh")
        require(len({root_id, seed_id, fresh_id}) == 3, "identities must be distinct")
        listing(s, "ls --ids /work", "ls --ids /work",
                f"file 3 fresh id={fresh_id}", f"file 4 seed id={seed_id}", "entries=2")
    generation, files = current(disk)
    require(generation == 3, f"host selected generation {generation}")
    require(files["/work/seed"]["object_id"] == seed_id, "host disagrees on /work/seed")
    require(
        files["/work/fresh"]["object_id"] == fresh_id, "host disagrees on /work/fresh"
    )
    with vm(args, root, disk, sector, f"{tag}-nordrand", cpu="Haswell,-rdrand") as s:
        require(
            identity(s, "/") == root_id and identity(s, "/work/seed") == seed_id,
            "reboot changed IDs",
        )
        again: bytes = s.command("namespace enable", TOP)
        require(
            f"EIDOLON_NAMESPACE_ENABLED already root={root_id}".encode() in again,
            repr(again),
        )
        refused: bytes = write_file(s, "other", "x")
        require(b"false" in refused, f"created a file without entropy: {refused!r}")
        s.command("discard", TOP)
        rewrite: bytes = write_file(s, "seed", "changed")
        require(b"true" in rewrite, f"rewriting needs no new identity: {rewrite!r}")
        s.command("commit", TOP, b"PUBLISHED generation=0004")
        require(identity(s, "/work/seed") == seed_id, "rewrite changed the identity")
    with vm(args, root, disk, sector, f"{tag}-cold") as s:
        for path, oid in (
            ("/", root_id),
            ("/work/seed", seed_id),
            ("/work/fresh", fresh_id),
        ):
            require(identity(s, path) == oid, f"cold boot changed {path}")
        s.command("eid", LUAU)
        require(luau(s, 'fs.read("seed")') == "changed", "rewrite lost")
        s.command(":quit", TOP)
        work_id = identity(s, "/work")
        system_id = identity(s, "/system")
        listing(s, "ls --ids /", "ls --ids /", f"directory 0 system id={system_id}",
                f"directory 0 work id={work_id}", "entries=2")
        before_rename = (f"file 3 fresh id={fresh_id}", f"file 7 seed id={seed_id}")
        s.command("eid-cap-dir /work", LUAU, b"SOURCE CPL3")
        s.command('h=fs.granted(); fs.dir_rename(h,"seed","renamed"); fs.dir_seal(h)', LUAU)
        s.command(":quit", TOP, b"DRAFT_READY")
        listing(s, "ls --ids", "ls --ids /work", *before_rename, "entries=2")
        s.command("commit 23", TOP, b"PUBLISHED generation=0005")
        after_rename = (f"file 3 fresh id={fresh_id}", f"file 7 renamed id={seed_id}")
        listing(s, "ls --ids", "ls --ids /work", *after_rename, "entries=2")
    generation, files = current(disk)
    require(generation == 5 and "/work/seed" not in files and
            files["/work/renamed"]["object_id"] == seed_id, "rename changed the object binding")
    committed = disk.read_bytes()
    with vm(args, root, disk, sector, f"{tag}-renamed") as s:
        listing(s, "ls --ids /work", "ls --ids /work", *after_rename, "entries=2")
    require(disk.read_bytes() == committed, "listing identities changed the volume")
    return root_id


def stat_fields(s: Session, path: str) -> dict[str, str]:
    return fields(line_starting(s.command(f"stat {path}", TOP), "stat "))


def timestamps_profile(args: argparse.Namespace, root: Path) -> str:
    """Enable timestamps inside Eidolon, stamp a create and a rewrite on
    different days, and agree with the host inspector across reboot."""
    disk: Path = root / "timed.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed"}))
    first: int = calendar.timegm((2031, 2, 3, 4, 5, 6))
    with vm(
        args, root, disk, 512, "ts-enable", extra=("-rtc", "base=2031-02-03T04:05:06")
    ) as s:
        require(
            stat_fields(s, "/work/seed").get("times") == "off", "times before enable"
        )
        # Random IDs too, so a file capability can read the times.
        s.command("namespace enable", TOP, b"EIDOLON_NAMESPACE_ENABLED mode=random128")
        enabled: str = line_starting(
            s.command("timestamps enable", TOP), "EIDOLON_TIMESTAMPS"
        )
        info: dict[str, str] = fields(enabled)
        require(
            enabled.startswith("EIDOLON_TIMESTAMPS_ENABLED")
            and info["generation"] == "0003",
            enabled,
        )
        require(first <= utc_seconds(info["published"]) <= first + 90, enabled)
        again: str = line_starting(
            s.command("timestamps enable", TOP), "EIDOLON_TIMESTAMPS"
        )
        require(again.startswith("EIDOLON_TIMESTAMPS_ENABLED already"), again)
        seed: dict[str, str] = stat_fields(s, "/work/seed")
        require(
            seed["created"] == "unknown" and seed["modified"] == "unknown", str(seed)
        )
        out: bytes = write_file(s, "fresh", "abc")
        require(b"true" in out, f"create on a timed volume: {out!r}")
        s.command("commit", TOP, b"PUBLISHED generation=0004")
        fresh: dict[str, str] = stat_fields(s, "/work/fresh")
        created: int = utc_seconds(fresh["created"])
        require(
            first <= created <= first + 90 and fresh["modified"] == fresh["created"],
            str(fresh),
        )
        s.command("eid", LUAU)
        seen: str = luau(s, 'fs.stat("fresh").created')
        require(abs(float(seen) - created) < 2, f"Luau fs.stat created {seen}")
        require(luau(s, 'fs.stat("seed").created') == "nil", "unknown time must be nil")
        s.command(":quit", TOP)
        s.command("eid-cap /work/fresh", LUAU)
        granted: str = luau(s, "fs.stat_cap(fs.granted()).created")
        require(abs(float(granted) - created) < 2, f"capability stat created {granted}")
        s.command(":quit", TOP)
    later: int = calendar.timegm((2032, 7, 8, 9, 10, 11))
    with vm(
        args, root, disk, 512, "ts-rewrite", extra=("-rtc", "base=2032-07-08T09:10:11")
    ) as s:
        require(
            fields(line_starting(s.command("stat /work/fresh", TOP), "stat "))[
                "created"
            ]
            == fresh["created"],
            "reboot changed a creation time",
        )
        out = write_file(s, "seed", "rewritten")
        require(b"true" in out, f"rewrite on a timed volume: {out!r}")
        s.command("commit", TOP, b"PUBLISHED generation=0005")
        seed = stat_fields(s, "/work/seed")
        require(seed["created"] == "unknown", str(seed))
        require(later <= utc_seconds(seed["modified"]) <= later + 90, str(seed))
        require(
            stat_fields(s, "/work/fresh")["modified"] == fresh["modified"],
            "untouched file",
        )
        published: int = utc_seconds(stat_fields(s, "/")["published"])
        require(later <= published <= later + 90, "publication time")
    generation, files = current(disk)
    require(generation == 5, f"host selected generation {generation}")
    host_seed: dict[str, Any] = files["/work/seed"]
    host_fresh: dict[str, Any] = files["/work/fresh"]
    require(host_seed["created_ns"] == 0, "host: seed creation is unknown")
    require(
        host_seed["modified_ns"] // 10**9 == utc_seconds(seed["modified"]), "host seed"
    )
    require(host_fresh["created_ns"] // 10**9 == created, "host fresh")
    return (
        "enabled inside Eidolon; create and rewrite stamped on their days; host agrees"
    )


LEDGER: str = "/system/native-fs-receipts"


def receipts_profile(args: argparse.Namespace, root: Path) -> str:
    """Receipts carry their staging time; a version 1 ledger is read and
    rewritten as version 2 with unknown times for its old records."""
    v1: bytes = b"EIDNFS1\0" + (5).to_bytes(8, "little") + (1).to_bytes(8, "little")
    v1 += bytes(range(32))
    disk: Path = root / "receipts.raw"
    disk.write_bytes(build_image(224, {"/work/seed": b"seed", LEDGER: v1}))
    base: int = calendar.timegm((2033, 3, 4, 5, 6, 7))
    with vm(
        args, root, disk, 512, "receipts", extra=("-rtc", "base=2033-03-04T05:06:07")
    ) as s:
        old: str = line_starting(s.command("receipt 5", TOP), "EIDOLON_NATIVE_FS")
        require(
            old.startswith("EIDOLON_NATIVE_FS_RECEIPT")
            and fields(old)
            == {
                "id": "0000000000000005",
                "generation": "0001",
                "state": "committed",
                "time": "unknown",
                "lineage": "0" * 32,
            },
            old,
        )
        absent: str = line_starting(s.command("receipt 7", TOP), "EIDOLON_NATIVE_FS")
        require(
            absent.startswith("EIDOLON_NATIVE_FS_ABSENT")
            and fields(absent)["state"] == "failed",
            absent,
        )
        retired: str = line_starting(s.command("receipt 3", TOP), "EIDOLON_NATIVE_FS")
        require(fields(retired)["state"] == "unknown", retired)
        out: bytes = write_file(s, "fresh", "abc")
        require(b"true" in out, f"draft for a receipt: {out!r}")
        s.command("commit 9", TOP, b"PUBLISHED generation=0002")
        new: str = line_starting(s.command("receipt 9", TOP), "EIDOLON_NATIVE_FS")
        stamped: dict[str, str] = fields(new)
        require(stamped["state"] == "committed", new)
        require(base <= utc_seconds(stamped["time"]) <= base + 90, new)
    generation, files = current(disk)
    require(generation == 2, f"host selected generation {generation}")
    out_path: Path = root / "ledger"
    with disk.open("rb") as stream:
        export(stream, files[LEDGER], out_path)
    ledger: bytes = out_path.read_bytes()
    require(ledger[:8] == b"EIDNFS3\0" and len(ledger) == 8 + 2 * 72, "ledger not v3")
    records: list[tuple[int, int, int]] = [
        (
            int.from_bytes(ledger[at : at + 8], "little"),
            int.from_bytes(ledger[at + 8 : at + 16], "little"),
            int.from_bytes(ledger[at + 48 : at + 56], "little"),
        )
        for at in range(8, len(ledger), 72)
    ]
    require(records[0] == (5, 1, 0), f"old record {records[0]}")
    require(ledger[24:56] == bytes(range(32)), "old digest not carried over")
    require(
        records[1][:2] == (9, 2)
        and records[1][2] // 10**9 == utc_seconds(stamped["time"]),
        f"new record {records[1]}",
    )
    return "receipts record staging time; version 1 ledger read and upgraded"



def listing(s: Session, cmd: str, *expected: str) -> None:
    out = s.command(cmd, TOP)
    lines = out.decode("ascii").splitlines()
    require(lines == [*expected, TOP.decode("ascii")], f"{cmd}: {lines!r}")


def lifecycle_restart_profile(args: argparse.Namespace, root: Path, sector: int) -> None:
    """Stop a VM with a sealed RAM draft and reopen its exact NVMe image."""
    name = f"lifecycle-{sector}"
    disk = root / f"{name}.raw"
    longest = "z" * 121
    baseline = build_image(
        224,
        {"/work/seed": b"seed", "/work/sub/deep": b"nested",
         "/workspace/deep": b"outside", "/workspace/deep-copy": b"not a match",
         f"/work/{longest}": b""},
        dirs=("/work/empty",),
    )
    disk.write_bytes(baseline)
    visible = ("directory 0 empty", "file 4 seed", "directory 0 sub", f"file 0 {longest}")
    with vm(args, root, disk, sector, f"{name}-staged") as s:
        s.command("help", TOP, b"ls [--ids] [PATH] | find NAME")
        listing(s, "ls", "ls /work", *visible, "entries=4")
        listing(s, "ls /", "ls /", "directory 0 work", "directory 0 workspace", "entries=2")
        listing(s, "ls /work/sub", "ls /work/sub", "file 6 deep", "entries=1")
        listing(s, "ls /work/empty", "ls /work/empty", "entries=0")
        listing(s, "find deep", "find deep", "file /work/sub/deep",
                "file /workspace/deep", "matches=2")
        listing(s, "find work", "find work", "directory /work", "matches=1")
        listing(s, f"find {longest}", f"find {longest}", f"file /work/{longest}", "matches=1")
        for query in ("Deep", "dee", "*"):
            listing(s, f"find {query}", f"find {query}", "matches=0")
        for cmd in ("find", "find /work/sub/deep", "find ..", "find deep copy", "find " + "z" * 127):
            listing(s, cmd, "usage: find NAME (one exact basename)")
        for path, rc in (("/work/missing", "04"), ("/work/seed", "06"),
                         (f"/work/{longest}", "06"), (f"/work/{longest}z", "03"),
                         ("/work/", "03"), ("/work/../workspace", "03"), ("work", "03")):
            listing(s, f"ls {path}", f"ls {path} refused rc={rc}")
        out = write_file(s, "staged", "lost")
        require(b"true" in out and has_line(bytes(s.log), "EIDOLON_GUEST_DRAFT_READY"),
                f"expected a sealed unpublished draft: {out!r}")
        require(b"generation 0001" in s.command("generation", TOP),
                "sealing unexpectedly published a generation")
        listing(s, "ls /work", "ls /work", *visible, "entries=4")
        listing(s, "find staged", "find staged", "matches=0")
    require(disk.read_bytes() == baseline, "stopped VM changed the unpublished image")

    with vm(args, root, disk, sector, f"{name}-cold") as s:
        status = line_starting(s.command("commit 1", TOP), "EIDOLON_NATIVE_FS")
        require(status.startswith("EIDOLON_NATIVE_FS_NOT_PUBLISHED"), status)
        absent = line_starting(s.command("receipt 1", TOP), "EIDOLON_NATIVE_FS")
        require(absent.startswith("EIDOLON_NATIVE_FS_ABSENT") and
                fields(absent)["state"] == "failed", absent)
        require(b"generation 0001" in s.command("generation", TOP),
                "a refused post-restart commit changed the generation")
        out = write_file(s, "staged", "fresh")
        require(b"true" in out, f"fresh draft refused: {out!r}")
        s.command("commit 1", TOP, b"PUBLISHED generation=0002")
        published = (*visible[:2], "file 5 staged", *visible[2:])
        listing(s, "ls", "ls /work", *published, "entries=5")
        listing(s, "find staged", "find staged", "file /work/staged", "matches=1")

    committed = disk.read_bytes()
    with vm(args, root, disk, sector, f"{name}-committed") as s:
        listing(s, "ls /work", "ls /work", *published, "entries=5")
        listing(s, "find staged", "find staged", "file /work/staged", "matches=1")
        receipt = line_starting(s.command("receipt 1", TOP), "EIDOLON_NATIVE_FS")
        require(receipt.startswith("EIDOLON_NATIVE_FS_RECEIPT") and
                fields(receipt)["state"] == "committed" and
                fields(receipt)["generation"] == "0002", receipt)
    require(disk.read_bytes() == committed, "console queries changed the committed image")
    generation, files = current(disk)
    require(generation == 2, f"host selected generation {generation}")
    out_path = root / f"{name}.data"
    with disk.open("rb") as stream:
        export(stream, files["/work/staged"], out_path)
    require(out_path.read_bytes() == b"fresh", "cold image contains the abandoned draft")

def main() -> None:
    p: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args: argparse.Namespace = p.parse_args()
    args.build_dir = args.build_dir.resolve()
    args.selector = "guest-native-source"
    args.memory = 512
    locale.setlocale(locale.LC_TIME, "C")
    with TemporaryDirectory(prefix="eid98-") as tmp:
        root: Path = Path(tmp)
        with ThreadPoolExecutor(max_workers=2) as pool:
            clock = pool.submit(clock_profile, args, root)
            entropy = pool.submit(entropy_profile, args, root)
            stamps = pool.submit(timestamps_profile, args, root)
            receipts = pool.submit(receipts_profile, args, root)
            print(f"Q35 clock: {clock.result()} PASS", flush=True)
            print(f"Q35 entropy: {entropy.result()} PASS", flush=True)
            print(f"Q35 timestamps: {stamps.result()} PASS", flush=True)
            print(f"Q35 receipts: {receipts.result()} PASS", flush=True)
            cases = [(sector, pool.submit(lifecycle_restart_profile, args, root, sector))
                     for sector in (512, 4096)]
            for sector, job in cases:
                job.result()
                print(f"Q35 lifecycle {sector}: sealed work is absent after restart; fresh publication reopens PASS",
                      flush=True)
                print(f"Q35 directory listing {sector}: immediate committed entries, refusals and cold persistence PASS",
                      flush=True)
                print(f"Q35 name lookup {sector}: exact committed names across directories and reboot PASS",
                      flush=True)
            roots: list[str] = list(
                pool.map(
                    lambda sector: namespace_profile(args, root, sector), (512, 4096)
                )
            )
        require(roots[0] != roots[1], "two fresh volumes drew the same root identity")
        for sector in (512, 4096):
            print(
                f"Q35 random-ID volume {sector}: enabled in Eidolon, identities stable "
                "across reboot and match the host reader, "
                "no creation without entropy PASS",
                flush=True,
            )
            print(f"Q35 directory identities {sector}: committed bindings and stable IDs across rename and reboot PASS",
                  flush=True)


if __name__ == "__main__":
    main()
