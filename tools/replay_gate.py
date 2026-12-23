"""The replay gate (R3): record a stored-program case, replay it, drop the log.

A gate that runs stored programs turns this on, and each case that ends is
recorded (run --record) and then replayed exactly. The replay must report
result=matched, except for the named leaks below. The log is then dropped,
which gives its frames back, so the gate's own frame accounting is the
same as without recording.

A run stopped from outside (deadline, console, storage, memory) replays
to its last logged call and reports end=outside; R9 places such an end
exactly. Those are counted apart.

Not replayed yet, and counted as such:
- launches granted threads or spawn: one-thread replay (R2) does not cover
  other threads or child sandboxes (R6, R7);
- launches the gate marks as not repeatable (see skip()).

A case whose end leaves something to settle first (a sealed draft) is
replayed at the next case or when the machine shuts down.
"""
from contextlib import contextmanager
import re
import threading

from check_guest_worker import TOP
from check_trial import require
from check_guest_record import RECORDING
from check_guest_replay import replay

LAUNCH = re.compile(r"^(run|start)( |$)")
UNREPLAYED_GRANTS = ("threads", "spawn")
# Leaks the plan already names, closed by a later milestone. Such a case
# must diverge; when it stops diverging, its entry here must go.
# (R4 closed the first, which-cpu on an application processor: cpuid is
# answered from the virtual profile, which names no core.)
KNOWN: tuple = ()


def output_divergence(m, out: bytes, ident: int, entries: int, entry: int) -> str | None:
    if (int(m.group(1)) != ident or m.group(2) != b"exact" or m.group(4) != b"diverged" or
            int(m.group(3)) != entry - 1 or entry > entries):
        return None
    if re.findall(rb"EIDOLON_REPLAY_END [^\r\n]*", out) != [m.group(0)]:
        return None
    detail = re.findall(rb"EIDOLON_REPLAY_(?:DIVERGED|ENVIRONMENT)[^\r\n]*", out)
    expected = rb"EIDOLON_REPLAY_DIVERGED entry=%d stamp=\d+ what=(?:registers|mailbox) call=output" % entry
    if len(detail) == 1 and re.fullmatch(expected, detail[0]) and out.index(detail[0]) < m.start():
        return detail[0].decode()
    return None


class Gate:
    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.replayed = 0
        self.entries = 0
        self.outside = 0
        self.known: dict = {}
        self.skipped: dict = {}
        self.failures: list = []

    def command(self, s, command: str) -> tuple:
        """The command to send, and whether its recording will be replayed.
        Anything waiting for replay goes first."""
        self.flush(s)
        if not LAUNCH.match(command):
            return command, None
        why = None
        grants = " ".join(re.findall(r"--grant[ =](\S+)", command))
        for grant in UNREPLAYED_GRANTS:
            if re.search(rf"(^|[ ,]){grant}(:|,| |$)", grants):
                why = f"{grant} (R6/R7)"
        if "--no-record" in command:
            why = why or "not recorded"
        if why:
            self.skip(why)
            return command, None
        verb, rest = command.split(" ", 1) if " " in command else (command, "")
        return f"{verb} --record {rest}".rstrip(), command

    def skip(self, why: str) -> None:
        with self.lock:
            self.skipped[why] = self.skipped.get(why, 0) + 1

    def after(self, s, out: bytes, original, deferred: bool = False) -> None:
        if original is None:
            return
        if b"EIDOLON_RECORDING_REFUSED reason=guard-overflow" in out:
            # R4.2: an image the guard cannot cover runs unrecorded.
            self.skip("guard overflow (R4.4)")
            return
        m = RECORDING.search(out)
        require(m is not None, f"replay gate: {original}: recorded launch left no recording {out[-1500:]!r}")
        pending = (int(m.group(1)), int(m.group(3)), m.group(6) == b"1", original)
        if deferred:
            s.replay_pending = getattr(s, "replay_pending", []) + [pending]
        else:
            self.check(s, *pending)

    def flush(self, s) -> None:
        pending, s.replay_pending = getattr(s, "replay_pending", []), []
        for item in pending:
            self.check(s, *item)

    def check(self, s, ident: int, entries: int, partial: bool, original: str) -> None:
        try:
            if partial:
                self.skip("log went partial")
                with self.lock:
                    self.failures.append(f"{original}: recording {ident} went partial after {entries} entries")
                return
            m, out = replay(s, str(ident))
        finally:
            self.drop(s, ident)
        known = next((why for pattern, why in KNOWN if pattern.search(original)), None)
        matched = (int(m.group(1)) == ident and m.group(2) == b"exact" and
                   int(m.group(3)) == entries and m.group(4) == b"matched")
        if known and output_divergence(m, out, ident, entries, 23):
            with self.lock:
                self.known[known] = self.known.get(known, 0) + 1
        elif known and matched:
            with self.lock:
                self.failures.append(f"{original}: a known leak ({known}) now replays; "
                                     f"remove it from replay_gate.KNOWN")
        elif not matched:
            detail = re.findall(rb"EIDOLON_REPLAY_(?:DIVERGED|ENVIRONMENT)[^\r\n]*", out)
            expected = "divergence at output entry 23" if known else f"match of {entries} entries"
            with self.lock:
                self.failures.append(f"{original}: expected exact {expected} for recording {ident}: "
                                     f"{m.group(0).decode()} {b' '.join(detail).decode(errors='replace')}")
        else:
            line = re.search(rb"EIDOLON_REPLAY_END [^\r\n]*", out).group(0)
            with self.lock:
                self.replayed += 1
                self.entries += entries
                self.outside += b" end=outside" in line

    def drop(self, s, ident: int) -> None:
        out = s.command(f"recording drop {ident}", TOP)
        require(f"EIDOLON_RECORDING_DROPPED id={ident} ".encode() in out,
                f"replay gate: recording drop {ident}: {out!r}")

    def leak(self, s, command: str) -> None:
        """The deliberate leak (test builds): its replay must diverge."""
        out = s.command(command.replace("run ", "run --record ", 1), TOP)
        if b"EIDOLON_LAUNCH_END" not in out:
            out += s.wait(b"EIDOLON_LAUNCH_END") + s.wait(b"\n")
        m = RECORDING.search(out)
        require(m is not None, f"replay gate: leak fixture: {out[-1500:]!r}")
        ident = int(m.group(1))
        try:
            require(b"LAUNCH LEAK " in out, f"replay gate: leak fixture: {out[-1500:]!r}")
            require(m.group(6) == b"0", f"replay gate: leak recording {ident} went partial")
            r, rout = replay(s, str(ident))
            detail = output_divergence(r, rout, ident, int(m.group(3)), 24)
            require(detail is not None,
                    f"replay gate: expected the deliberate leak at output entry 24: {rout[-2000:]!r}")
        finally:
            self.drop(s, ident)
        print(f"replay gate: the deliberate leak diverges ({detail}) PASS", flush=True)

    def report(self, what: str) -> None:
        skipped = ", ".join(f"{n} {why}" for why, n in sorted(self.skipped.items())) or "none"
        known = "; ".join(f"{n} diverge as expected: {why}" for why, n in sorted(self.known.items()))
        require(not self.failures, f"replay gate ({what}): {len(self.failures)} cases did not replay:\n  " +
                "\n  ".join(self.failures))
        require(self.replayed > 0, f"replay gate ({what}): nothing was replayed")
        print(f"replay gate ({what}): {self.replayed} recorded cases replayed exactly "
              f"({self.entries} entries; {self.outside} ended from outside, checked to their last "
              f"call); not replayed: {skipped}" + (f"; known leaks: {known}" if known else "") +
              " PASS", flush=True)


@contextmanager
def flushed(gate, booted):
    """Replay what is still pending before the machine shuts down."""
    with booted as s:
        yield s
        if gate:
            gate.flush(s)
