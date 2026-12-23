#!/usr/bin/env python3
"""Decode a replay recording (format 2, guest/kernel_record.inc).

Written from the format description, not from the recorder's code, so a
test that decodes a log with it checks the recorder against the format.
"""
from dataclasses import dataclass, field
import hashlib
import struct

FRAME_FIELDS = ("rax", "rbx", "rcx", "rdx", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12",
                "r13", "r14", "r15", "vec", "error", "rip", "cs", "flags", "rsp", "ss")
FX_BYTES = 832
KIND_CALL, KIND_COUNTER = 1, 2


class LogError(ValueError):
    pass


@dataclass
class Header:
    revision: str
    image_sha256: bytes
    mailbox_bytes: int
    argv: list
    time_ms: int
    memory_bytes: int
    granted: int
    caps: list
    vendor: str
    cpuid1_eax: int
    hypervisor: str
    cr0: int
    cr4: int
    xcr0: int
    efer: int
    cpuid_fault: int
    guard: int
    ap_slot: int
    profile: "Profile | None" = None
    profile_id: bytes = b""
    guarantee: int = 0
    mediation: int = 0  # bits: MEDIATION_GUARD, MEDIATION_FAULT
    guard_starts: int = 0


# A header's mediation bits: the debug-register guard, CPUID faulting (R4.3),
# page stepping (R4.4). Informational: a replay chooses its own.
MEDIATION_GUARD = 1
MEDIATION_FAULT = 2
MEDIATION_STEP = 4


@dataclass
class Profile:
    """The virtual CPU profile (R4.2), from its canonical encoding."""

    format: int
    policy: int
    kind: int
    xcr0: int
    cr4: int
    leaves: dict

    def answer(self, leaf: int, sub: int = 0) -> tuple:
        key = (leaf, sub if leaf in (7, 0xD) else self.first_sub(leaf))
        return self.leaves.get(key, (0, 0, 0, 0))

    def first_sub(self, leaf: int) -> int:
        subs = sorted(s for (l, s) in self.leaves if l == leaf)
        return subs[0] if subs else 0


def profile_id(encoded: bytes) -> bytes:
    """The id covers the encoding with the kind byte zeroed."""
    return hashlib.sha256(encoded[:8] + b"\0" + encoded[9:]).digest()


def decode_profile(encoded: bytes) -> Profile:
    if encoded[:4] != b"VCPU":
        raise LogError("not a profile")
    fmt, policy, kind = struct.unpack_from("<HHB", encoded, 4)
    xcr0, cr4, n = struct.unpack_from("<QQH", encoded, 9)
    if fmt != 1 or len(encoded) != 27 + 24 * n:
        raise LogError("profile format")
    leaves = {}
    for i in range(n):
        leaf, sub, a, b, c, d = struct.unpack_from("<6I", encoded, 27 + 24 * i)
        leaves[(leaf, sub)] = (a, b, c, d)
    return Profile(fmt, policy, kind, xcr0, cr4, leaves)


@dataclass
class Entry:
    stamp: int
    thread: int
    kind: int
    op: int
    args: tuple
    state_digest: bytes  # 32: the registers' digest, then the vector state's
    mail_digest: bytes
    presented: list  # changes against the thread's previous mailbox: (offset, length, digest)
    changed: dict = field(default_factory=dict)
    ranges: list = field(default_factory=list)  # changes the kernel made


@dataclass
class End:
    reason: str
    detail: str
    status: int
    fault_address: int
    open_call: Entry | None
    thread: int
    frame: dict
    fx: bytes
    fs_base: int
    selectors: tuple


@dataclass
class Log:
    header: Header
    payloads: dict = field(default_factory=dict)
    entries: list = field(default_factory=list)
    partial_at: tuple | None = None
    invalidated: str | None = None
    end: End | None = None


class Reader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.at = 0

    def take(self, n: int) -> bytes:
        if self.at + n > len(self.data):
            raise LogError(f"truncated at {self.at} wanting {n}")
        out = self.data[self.at:self.at + n]
        self.at += n
        return out

    def u(self, size: int) -> int:
        return int.from_bytes(self.take(size), "little")

    def text(self) -> str:
        return self.take(self.u(1)).decode()


def changes(r: Reader) -> list:
    return [(r.u(2), r.u(2), r.take(16)) for _ in range(r.u(2))]


def call(r: Reader) -> Entry:
    stamp, thread, kind, op = r.u(8), r.u(1), r.u(1), r.u(8)
    args = (r.u(8), r.u(8), r.u(8))
    state, mail = r.take(32), r.take(16)  # registers then vector state; mailbox
    return Entry(stamp, thread, kind, op, args, state, mail, changes(r))


def decode(data: bytes) -> Log:
    r = Reader(data)
    if r.take(1) != b"H" or r.take(8) != b"EIDREC02":
        raise LogError("not a format 2 log")
    revision = r.text()
    image = r.take(32)
    mailbox_bytes = r.u(4)
    argv = [r.take(r.u(2)).decode() for _ in range(r.u(4))]
    time_ms, memory, granted = r.u(8), r.u(8), r.u(8)
    caps = [(r.u(8), r.u(8)) for _ in range(r.u(4))]
    vendor = r.take(12).decode(errors="replace")
    eax = r.u(4)
    hypervisor = r.take(12).rstrip(b"\0").decode(errors="replace")
    cr0, cr4, xcr0, efer = (r.u(8) for _ in range(4))
    header = Header(revision, image, mailbox_bytes, argv, time_ms, memory, granted, caps, vendor, eax, hypervisor,
                    cr0, cr4, xcr0, efer, r.u(1), r.u(1), r.u(1))
    encoded = r.take(r.u(2))
    header.profile = decode_profile(encoded)
    header.profile_id = r.take(32)
    if profile_id(encoded) != header.profile_id:
        raise LogError("profile id does not match its encoding")
    header.guarantee, header.mediation, header.guard_starts = r.u(1), r.u(1), r.u(1)
    log = Log(header)
    while r.at < len(data):
        tag = r.take(1)
        if tag == b"P":
            digest = r.take(16)
            body = r.take(r.u(4))
            if hashlib.sha256(body).digest()[:16] != digest:
                raise LogError(f"payload digest mismatch at {r.at}")
            log.payloads[digest] = body
        elif tag == b"E":
            if log.partial_at or log.end:
                raise LogError("entry after partial mark or end")
            e = call(r)
            mask = r.u(4)
            e.changed = {FRAME_FIELDS[i]: r.u(8) for i in range(len(FRAME_FIELDS)) if mask >> i & 1}
            e.ranges = changes(r)
            log.entries.append(e)
        elif tag == b"X":
            log.partial_at = (r.u(8), r.u(8))
        elif tag == b"V":
            # R4.4: the run left what its mediation promises; entries stop.
            log.partial_at = (r.u(8), r.u(8))
            log.invalidated = r.text()
        elif tag == b"Z":
            reason, detail, status, address = r.text(), r.text(), r.u(8), r.u(8)
            open_call = call(r) if r.u(1) else None
            thread = r.u(1)
            frame = dict(zip(FRAME_FIELDS, struct.unpack("<22Q", r.take(176))))
            fx = r.take(FX_BYTES)
            fs_base = r.u(8)
            log.end = End(reason, detail, status, address, open_call, thread, frame, fx, fs_base,
                          tuple(r.u(2) for _ in range(4)))
        else:
            raise LogError(f"unknown record {tag!r} at {r.at - 1}")
    if log.end is None:
        raise LogError("no end record")
    return log


def apply(log: Log, base: bytes, ranges: list, what: str) -> bytes:
    out = bytearray(base)
    for off, length, digest in ranges:
        body = log.payloads.get(digest)
        if body is None or len(body) != length or off + length > len(out):
            raise LogError(f"{what}: missing or misplaced payload")
        out[off:off + length] = body
    return bytes(out)


def mailboxes(log: Log):
    """Rebuild each call's presented mailbox and the mailbox it left, per
    thread, checking every digest. Yields (entry, presented, after)."""
    size = log.header.mailbox_bytes
    after: dict = {}
    calls = list(log.entries) + ([log.end.open_call] if log.end.open_call else [])
    for e in calls:
        if e.kind != KIND_CALL:
            if e.presented:
                raise LogError(f"entry {e.stamp}: a counter read with a mailbox")
            yield e, None, None
            continue
        before = apply(log, after.get(e.thread, bytes(size)), e.presented, f"entry {e.stamp} presented")
        if hashlib.sha256(before).digest()[:16] != e.mail_digest:
            raise LogError(f"entry {e.stamp}: presented mailbox digest")
        result = apply(log, before, e.ranges, f"entry {e.stamp} result")
        after[e.thread] = result
        yield e, before, result
