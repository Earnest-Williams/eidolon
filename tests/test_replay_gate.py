from contextlib import nullcontext, redirect_stdout
from io import StringIO
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from replay_gate import Gate, flushed

AP = "run --ap 1 /work/bin/launch-safe.elf which-cpu"
POOL = "run --pool 2 --time 1000 /work/bin/launch-safe.elf which-cpu"
PLAIN = "run /work/bin/launch-safe.elf which-cpu"
LEAK = "run /work/bin/launch-safe.elf leak"
CPU = "EIDOLON_REPLAY_DIVERGED entry=23 stamp=2225 what=registers call=output"
TSC = "EIDOLON_REPLAY_DIVERGED entry=24 stamp=570 what=registers call=output"
ENV = "EIDOLON_REPLAY_ENVIRONMENT reason=out-of-memory"


def recording(partial=0):
    return (f"EIDOLON_RECORDING id=7 receipt=9 entries=33 bytes=6965 frames=2 partial={partial} "
            f"sha256={'0' * 64}\r\nEIDOLON_LAUNCH_END status=2 reason=exit receipt=9\r\n").encode()


class Serial:
    def __init__(self, result="matched", entries=33, detail="", mode="exact", ident=7, suffix=""):
        self.log = bytearray()
        self.commands = []
        self.reply = (f"{detail}\r\nEIDOLON_REPLAY_END recording={ident} mode={mode} entries={entries} "
                      f"result={result}{suffix}\r\nEIDOLON_LAUNCH_END status=0 replay=1\r\n").encode()
        self.drop = b"EIDOLON_RECORDING_DROPPED id=7 frames=2\r\n"
        self.launch = b"LAUNCH LEAK 123\r\n" + recording()

    def command(self, cmd, prompt):
        self.commands.append(cmd)
        out = {"replay 7": self.reply, "recording drop 7": self.drop,
               LEAK.replace("run ", "run --record "): self.launch}[cmd]
        self.log.extend(out)
        return out


class ReplayGate(unittest.TestCase):
    def reject(self, s, command, partial=0):
        gate = Gate()
        gate.after(Serial(), recording(), PLAIN)
        gate.after(s, recording(partial), command)
        self.assertEqual(s.commands, (["replay 7"] if not partial else []) + ["recording drop 7"])
        with self.assertRaises(RuntimeError) as error, redirect_stdout(StringIO()):
            gate.report("test")
        self.assertIn(command, str(error.exception))
        self.assertFalse(gate.known)
        self.assertEqual((gate.replayed, gate.entries, gate.outside), (1, 33, 0))
        return str(error.exception)

    def test_known(self):
        gate = Gate()
        gate.after(Serial(), recording(), PLAIN)
        for command in (AP, POOL):
            s = Serial("diverged", 22, CPU)
            gate.after(s, recording(), command)
            self.assertEqual(s.commands, ["replay 7", "recording drop 7"])
        with redirect_stdout(StringIO()):
            gate.report("test")
        self.assertEqual(list(gate.known.values()), [2])
        self.assertEqual((gate.replayed, gate.entries), (1, 33))

    def test_environment(self):
        message = self.reject(Serial("environment", 22, ENV), POOL)
        self.assertIn("result=environment", message)
        self.assertIn(ENV, message)

    def test_fixed_leak(self):
        self.assertIn("remove", self.reject(Serial(), AP))

    def test_unrelated_divergence(self):
        for s in (Serial("diverged", 22), Serial("diverged", 22, CPU, mode="compare"),
                  Serial("diverged", 22, CPU, ident=8), Serial("diverged", 21, CPU),
                  Serial("diverged", 23, TSC), Serial("diverged", 22, CPU.replace("output", "map")),
                  Serial("diverged", 22, CPU.replace("registers", "log")),
                  Serial("diverged", 22, CPU, suffix=" end=outside"),
                  Serial("diverged", 22, ENV + "\r\n" + CPU)):
            with self.subTest(reply=s.reply):
                self.reject(s, AP)

    def test_known_alone_is_insufficient(self):
        gate = Gate()
        gate.after(Serial("diverged", 22, CPU), recording(), AP)
        with self.assertRaisesRegex(RuntimeError, "nothing was replayed"):
            gate.report("test")

    def test_failed_drop(self):
        s = Serial()
        s.drop = b"EIDOLON_RECORDING_DROPPED id=8 frames=2\r\n"
        with self.assertRaisesRegex(RuntimeError, "recording drop 7"):
            Gate().after(s, recording(), PLAIN)
        self.assertEqual(s.commands, ["replay 7", "recording drop 7"])

    def test_deferred_partial(self):
        gate = Gate()
        s = Serial()
        gate.after(Serial(), recording(), PLAIN)
        gate.after(s, recording(1), POOL, deferred=True)
        self.assertFalse(s.commands)
        gate.flush(s)
        gate.flush(s)
        self.assertEqual(s.commands, ["recording drop 7"])
        self.assertEqual(gate.skipped, {"log went partial": 1})
        with self.assertRaisesRegex(RuntimeError, "recording 7 went partial"), redirect_stdout(StringIO()):
            gate.report("test")

    def test_partial_known(self):
        self.assertIn("partial", self.reject(Serial(), POOL, 1))

    def test_partial_ordinary(self):
        self.assertIn("partial", self.reject(Serial(), PLAIN, 1))

    def test_ordinary(self):
        for s in (Serial("diverged", 22, CPU), Serial("environment", 3, ENV), Serial(entries=32),
                  Serial(mode="compare"), Serial(ident=8)):
            with self.subTest(reply=s.reply):
                self.reject(s, PLAIN)

    def test_similar_name(self):
        self.reject(Serial("diverged", 22, CPU), AP + "-other")

    def test_exclusions(self):
        gate = Gate()
        s = Serial()
        for option in ("--grant threads", "--grant=file:/x,spawn:2", "--no-record"):
            cmd = f"start {option} /work/bin/launch-safe.elf"
            self.assertEqual(gate.command(s, cmd), (cmd, None))
        self.assertEqual(gate.skipped, {"threads (R6/R7)": 1, "spawn (R6/R7)": 1, "not recorded": 1})
        self.assertEqual(gate.command(s, "pool show"), ("pool show", None))
        self.assertEqual(gate.command(s, PLAIN), (PLAIN.replace("run ", "run --record "), PLAIN))
        self.assertFalse(s.commands)

    def test_deferred_outside(self):
        gate = Gate()
        s = Serial(suffix=" end=outside")
        with flushed(gate, nullcontext(s)):
            gate.after(s, recording(), PLAIN, deferred=True)
            self.assertFalse(s.commands)
        gate.flush(s)
        self.assertEqual(s.commands, ["replay 7", "recording drop 7"])
        self.assertEqual((gate.replayed, gate.entries, gate.outside), (1, 33, 1))

    def test_deliberate(self):
        gate = Gate()
        for what in ("registers", "mailbox"):
            s = Serial("diverged", 23, TSC.replace("registers", what))
            with redirect_stdout(StringIO()):
                gate.leak(s, LEAK)
            self.assertEqual(s.commands[1:], ["replay 7", "recording drop 7"])

    def test_deliberate_partial(self):
        s = Serial("diverged", 23, TSC)
        s.launch = b"LAUNCH LEAK 123\r\n" + recording(1)
        with self.assertRaisesRegex(RuntimeError, "partial"), redirect_stdout(StringIO()):
            Gate().leak(s, LEAK)
        self.assertEqual(s.commands[1:], ["recording drop 7"])

    def test_deliberate_failure(self):
        gate = Gate()
        for s in (Serial("diverged", 22, CPU), Serial("environment", 1, ENV), Serial()):
            with self.subTest(reply=s.reply), redirect_stdout(StringIO()):
                with self.assertRaises(RuntimeError):
                    gate.leak(s, LEAK)
                self.assertEqual(s.commands[1:], ["replay 7", "recording drop 7"])


if __name__ == "__main__":
    unittest.main()
