import os
import subprocess
import sys
import time
from threading import Event
import unittest

from model_host import ModelFrames, encode_frame
from tool_host import HEADER, LIMITS, LOG_MAX, PATCH_MAX, REQUEST, Job, Transcript, Interrupted, supervise


class HostTests(unittest.TestCase):
    def test_wire_patch_bound(self):
        head = HEADER.pack(1, 11, 16, b"1"*40) + b"fixed-point"
        body = head + b"}~" * (PATCH_MAX//2)
        frame = encode_frame(REQUEST, 7, body)
        parser = ModelFrames({REQUEST: LIMITS[REQUEST]})
        found = []
        for at in range(0, len(frame), 137):
            found.extend(parser.feed(frame[at:at+137]))
        self.assertEqual(found, [(REQUEST, 7, body)])
        self.assertEqual(len(Job.decode(found[0][2]).patch), PATCH_MAX)
        with self.assertRaises(ValueError):
            Job.decode(body+b"x")
        with self.assertRaises(ValueError):
            Job.decode(HEADER.pack(1, 4, 0, b"1"*40)+b"name")
        with self.assertRaises(ValueError):
            Job.decode(HEADER.pack(1, 1, 5, b"?"*40)+b"a")

    def test_bounded_output(self):
        log = Transcript()
        code = supervise([sys.executable, "-c", "print('x'*100000)"],
                         time.monotonic()+2, Event(), transcript=log)
        self.assertEqual(code, 0)
        payload = log.result(2, "exit=0")
        self.assertEqual(len(payload), 1+LOG_MAX)
        self.assertTrue(payload.endswith(b"[transcript truncated]\n"))

    def test_deadline_and_no_inherited_environment(self):
        os.environ["EIDOLON_TOOL_SECRET_TEST"] = "outside"
        log = Transcript()
        try:
            with self.assertRaises(Interrupted):
                supervise([sys.executable,"-c",
                           "import os,time; print(os.getenv('EIDOLON_TOOL_SECRET_TEST'), flush=True); time.sleep(60)"],
                          time.monotonic()+.4, Event(), transcript=log)
        finally:
            del os.environ["EIDOLON_TOOL_SECRET_TEST"]
        self.assertEqual(bytes(log.data), b"None\n")


if __name__ == "__main__":
    if not unittest.main(exit=False).result.wasSuccessful():
        raise SystemExit(1)
    print("Host tool codec and supervisor: bounds and deadline PASS")
