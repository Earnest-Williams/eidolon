from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import select
import struct
import sys
from threading import Event, Thread
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from model_host import (
    ModelFrames,
    WIRE_ESCAPE,
    WIRE_REFUSED,
    WIRE_REQUEST,
    WIRE_REQUEST_MAX,
    WIRE_REPLY_MAX,
    WIRE_SUCCESS,
    bridge_v2,
    decode_messages,
    encode_frame,
)


class Frames(unittest.TestCase):
    def test_golden(self):
        expected = bytes.fromhex("7e02010807060504030201030000007d5e7d5d0084861d6d7e")
        self.assertEqual(encode_frame(WIRE_REQUEST, 0x0102030405060708, b"~}\0"), expected)
        reader = ModelFrames({WIRE_REQUEST: WIRE_REQUEST_MAX})
        self.assertEqual(list(reader.feed(expected)), [(WIRE_REQUEST, 0x0102030405060708, b"~}\0")])

    def test_recovery_and_bounded_input(self):
        reader = ModelFrames({WIRE_REQUEST: WIRE_REQUEST_MAX})
        valid = encode_frame(WIRE_REQUEST, 7, b"new")
        corrupted = bytearray(encode_frame(WIRE_REQUEST, 5, b"old"))
        corrupted[16] ^= 1
        incomplete = encode_frame(WIRE_REQUEST, 6, b"short")[:11] + bytes((WIRE_ESCAPE,))
        stream = b"firmware noise" + bytes(corrupted) + incomplete + b"x" * 8192 + valid
        frames = []
        for value in stream:
            frames.extend(reader.feed(bytes((value,))))
            self.assertLessEqual(len(reader.buffer), reader.maximum)
        self.assertEqual(frames, [(WIRE_REQUEST, 7, b"new")])

    def test_max_reply_and_status_are_distinct(self):
        body = b"~}\0a" * (WIRE_REPLY_MAX // 4)
        reader = ModelFrames({WIRE_SUCCESS: WIRE_REPLY_MAX, WIRE_REFUSED: 0})
        stream = encode_frame(WIRE_SUCCESS, 1, body) + encode_frame(WIRE_REFUSED, 2, b"")
        stream += encode_frame(WIRE_SUCCESS, 3, b"")
        self.assertEqual(list(reader.feed(stream)),
                         [(WIRE_SUCCESS, 1, body), (WIRE_REFUSED, 2, b""), (WIRE_SUCCESS, 3, b"")])
        with self.assertRaises(ValueError):
            encode_frame(WIRE_SUCCESS, 1, body + b"x")

    def test_roles_and_length(self):
        messages = [(1, b"behave"), (2, "Allez é".encode()), (3, b"non\0")]
        data = b"\x03" + b"".join(struct.pack("<BH", role, len(text)) + text for role, text in messages)
        self.assertEqual(decode_messages(data), [
            {"role": "system", "content": "behave"},
            {"role": "user", "content": "Allez é"},
            {"role": "assistant", "content": "non\0"},
        ])
        for malformed in (data[:-1], data + b"extra", b"\x09" + data[1:], b"\x01\x02\x01\x00\xff"):
            with self.subTest(malformed=malformed), self.assertRaises(ValueError):
                decode_messages(malformed)


    def test_adapter_handles_a_new_request_while_old_reply_is_held(self):
        held, release = Event(), Event()
        seen = []
        long_reply = "é" * 20480

        class Endpoint(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_POST(self):
                request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                messages = request["messages"]
                seen.append(messages)
                if messages[-1]["content"] == "hold":
                    held.set()
                    release.wait(5)
                    reply = "late"
                else:
                    reply = long_reply
                body = json.dumps({"choices": [{"message": {"content": reply}}]}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        def request(ident, messages):
            raw = bytes((len(messages),))
            for role, value in messages:
                raw += struct.pack("<BH", role, len(value)) + value
            return encode_frame(WIRE_REQUEST, ident, raw)

        dec = ModelFrames({WIRE_SUCCESS: WIRE_REPLY_MAX, WIRE_REFUSED: 0})

        def receive(source):
            end = time.monotonic() + 5
            while time.monotonic() < end:
                ready, _, _ = select.select([source], [], [], max(0, end - time.monotonic()))
                if not ready:
                    break
                data = source.read1(4096)
                if not data:
                    break
                frames = list(dec.feed(data))
                if frames:
                    self.assertEqual(len(frames), 1)
                    return frames[0]
            self.fail("adapter produced no model frame")

        tx_r, tx_w = os.pipe()
        rx_r, rx_w = os.pipe()
        with (ThreadingHTTPServer(("127.0.0.1", 0), Endpoint) as http,
              os.fdopen(tx_r, "rb") as guest_in, os.fdopen(tx_w, "wb") as guest_out,
              os.fdopen(rx_r, "rb") as host_in, os.fdopen(rx_w, "wb") as host_out):
            server = Thread(target=http.serve_forever, daemon=True)
            bridge = Thread(target=bridge_v2, args=(guest_in, host_out, http.server_port, "fixture", 5),
                            daemon=True)
            server.start()
            bridge.start()
            try:
                guest_out.write(request(1, [(2, b"hold")]))
                guest_out.flush()
                self.assertTrue(held.wait(3))
                guest_out.write(request(2, [(1, b"first"), (2, b"second"), (3, b"third")]))
                guest_out.flush()
                self.assertEqual(receive(host_in), (WIRE_SUCCESS, 2, long_reply.encode()))
                self.assertEqual(seen[1], [
                    {"role": "system", "content": "first"},
                    {"role": "user", "content": "second"},
                    {"role": "assistant", "content": "third"},
                ])
                release.set()
                self.assertEqual(receive(host_in), (WIRE_SUCCESS, 1, b"late"))
            finally:
                release.set()
                guest_out.close()
                bridge.join(6)
                http.shutdown()
                server.join()
            self.assertFalse(bridge.is_alive())


class GuestReboot(unittest.TestCase):
    """The adapter outlives an in-place guest reboot; IDs restart or jump."""

    def run_case(self, old_id, new_id):
        held, release, abandoned = Event(), Event(), Event()

        class Endpoint(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                prompt = body["messages"][-1]["content"]
                if prompt == "old":
                    held.set()
                    release.wait(10)
                text = json.dumps({"choices": [{"message": {"content": prompt + "-reply"}}]}).encode()
                try:
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(text)))
                    self.end_headers()
                    self.wfile.write(text)
                    self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError):
                    abandoned.set()

        def request(ident, prompt):
            return encode_frame(WIRE_REQUEST, ident, bytes((1, 2)) + struct.pack("<H", len(prompt)) + prompt)

        dec = ModelFrames({WIRE_SUCCESS: WIRE_REPLY_MAX, WIRE_REFUSED: 0})

        def frames(source, seconds):
            found, end = [], time.monotonic() + seconds
            while time.monotonic() < end:
                ready, _, _ = select.select([source], [], [], max(0, end - time.monotonic()))
                if not ready:
                    break
                data = source.read1(4096)
                if not data:
                    break
                found.extend(dec.feed(data))
            return found

        tx_r, tx_w = os.pipe()
        rx_r, rx_w = os.pipe()
        with (ThreadingHTTPServer(("127.0.0.1", 0), Endpoint) as http,
              os.fdopen(tx_r, "rb") as guest_in, os.fdopen(tx_w, "wb") as guest_out,
              os.fdopen(rx_r, "rb") as host_in, os.fdopen(rx_w, "wb") as host_out):
            server = Thread(target=http.serve_forever, daemon=True)
            bridge = Thread(target=bridge_v2, args=(guest_in, host_out, http.server_port, "fixture", 8),
                            daemon=True)
            server.start()
            bridge.start()
            try:
                guest_out.write(request(old_id, b"old"))
                guest_out.flush()
                self.assertTrue(held.wait(3))
                guest_out.write(request(new_id, b"fresh"))  # first request of the next boot
                guest_out.flush()
                self.assertEqual(frames(host_in, 2), [(WIRE_SUCCESS, new_id, b"fresh-reply")])
                release.set()
                self.assertEqual(frames(host_in, 1), [])  # the old boot's reply is never sent
            finally:
                release.set()
                guest_out.close()
                bridge.join(6)
                http.shutdown()
                server.join()
            self.assertFalse(bridge.is_alive())

    def test_restarted_ids(self):
        self.run_case(3, 1)

    def test_same_id(self):
        self.run_case(1, 1)

    def test_jumped_ids(self):
        self.run_case(5 << 32, 9 << 32)


if __name__ == "__main__":
    unittest.main()
