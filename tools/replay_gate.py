"""The replay gate (R3): record a stored-program case, replay it, drop the log.

A gate that runs stored programs turns this on, and each case that ends is
recorded (run --record) and then replayed exactly. The replay must report
result=matched; anything else fails the gate. The log is then dropped,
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
KNOWN = (
    (re.compile(r"--(ap|pool) \S+ .*which-cpu"),
     "cpuid leaf 1 carries the local APIC ID, and replay runs on the boot core (F8, R4)"),
)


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
        if partial:
            # A partial log replays only up to its mark, by design.
            self.skip("log went partial")
            self.drop(s, ident)
            return
        m, out = replay(s, str(ident))
        known = next((why for pattern, why in KNOWN if pattern.search(original)), None)
        if known:
            with self.lock:
                if m.group(4) == b"matched":
                    self.failures.append(f"{original}: a known leak ({known}) now replays; "
                                         f"remove it from replay_gate.KNOWN")
                else:
                    self.known[known] = self.known.get(known, 0) + 1
            self.drop(s, ident)
            return
        if m.group(4) != b"matched" or m.group(2) != b"exact" or int(m.group(3)) != entries:
            detail = re.findall(rb"EIDOLON_REPLAY_(?:DIVERGED|ENVIRONMENT)[^\r\n]*", out)
            with self.lock:
                self.failures.append(f"{original}: {m.group(0).decode()} "
                                     f"{b' '.join(detail).decode(errors='replace')}")
        else:
            line = re.search(rb"EIDOLON_REPLAY_END [^\r\n]*", out).group(0)
            with self.lock:
                self.replayed += 1
                self.entries += entries
                self.outside += b" end=outside" in line
        self.drop(s, ident)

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
        require(m is not None and b"LAUNCH LEAK " in out, f"replay gate: leak fixture: {out[-1500:]!r}")
        r, rout = replay(s, m.group(1).decode())
        require(r.group(4) == b"diverged", f"replay gate: the deliberate leak was not caught: {rout[-2000:]!r}")
        detail = re.search(rb"EIDOLON_REPLAY_DIVERGED[^\r\n]*", rout).group(0).decode()
        self.drop(s, int(m.group(1)))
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
