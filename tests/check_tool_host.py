import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from threading import Event
import unittest

from model_host import ModelFrames, encode_frame
from tool_host import (HEADER, LIMITS, LOG_MAX, NOT_OFFERED, OK, PATCH_MAX, REQUEST, RESULT, Job,
                       ToolHost, Transcript, Interrupted, supervise)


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


PIN = "1"*40


def request(profile):
    name = profile.encode()
    return HEADER.pack(1, len(name), 30, PIN.encode()) + name


class SessionTests(unittest.TestCase):
    """The adapter outlives a guest reboot; request ids restart at 1."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        config = Path(directory.name)/"host.json"
        config.write_text(json.dumps({"host": "unit", "tools": {"lub-test": {
            "repo": directory.name, "pin": PIN, "profiles": ["fixed-point"], "max_seconds": 30}}}))
        self.host = ToolHost(config)
        self.sent = []
        self.addCleanup(self.host.close)

    def send(self, kind, request_id, payload=b""):
        self.sent.append((kind, request_id, payload[:1]))

    def test_request_after_reboot_is_answered(self):
        for request_id in (1, 2, 3):
            self.host.dispatch(REQUEST, request_id, request("unknown"), self.send)
        self.host.dispatch(REQUEST, 1, request("unknown"), self.send)
        self.assertEqual(self.sent[-1], (RESULT, 1, bytes((NOT_OFFERED,))))
        self.assertEqual(len(self.sent), 4)

    def test_job_from_old_session_cannot_answer_new_one(self):
        started, releases = [], [Event(), Event()]

        def finish(request_id, job, offer, deadline, cancel, send):
            release = releases[len(started)]
            started.append(request_id)
            release.wait(5)
            self.host._finished(cancel, request_id, bytes((OK,)), send)

        self.host.finish = finish
        self.host.dispatch(REQUEST, 1, request("fixed-point"), self.send)
        self.host.dispatch(REQUEST, 2, request("fixed-point"), self.send)  # busy
        old = self.host.active
        self.host.dispatch(REQUEST, 1, request("fixed-point"), self.send)  # rebooted
        new = self.host.active
        self.assertTrue(old[1].is_set())
        self.assertIsNot(new, old)
        releases[0].set()
        old[2].join(5)
        self.assertIs(self.host.active, new)  # old cleanup kept the new job
        releases[1].set()
        new[2].join(5)
        self.assertEqual(started, [1, 1])
        self.assertEqual([s[1] for s in self.sent], [2, 1])
        self.assertIsNone(self.host.active)


if __name__ == "__main__":
    if not unittest.main(exit=False).result.wasSuccessful():
        raise SystemExit(1)
    print("Host tool codec and supervisor: bounds and deadline PASS")
