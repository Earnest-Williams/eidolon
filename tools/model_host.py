#!/usr/bin/env python3
"""Bridge private QEMU COM2 pipes to a local chat-completions server."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import http.client
import json
import os
from pathlib import Path
import secrets
import socket
import stat
import struct
import sys
from threading import BoundedSemaphore, Event, Lock, Thread, Timer
import time
import zlib

from tool_host import (CANCEL, new_session, LIMITS as TOOL_LIMITS, NOT_OFFERED, REQUEST as TOOL_REQUEST,
                       RESULT as TOOL_RESULT, ToolHost)

WIRE_HTTP_MAX = 512 * 1024
WIRE_TOKEN_LIMIT = 8192
WIRE_CONCURRENT = 2
DEFAULT_TIMEOUT = 240
MAX_TIMEOUT = 3600


WIRE_VERSION = 2
WIRE_REQUEST = 1
WIRE_SUCCESS = 2
WIRE_REFUSED = 3
INBOX_LIST, INBOX_READ, INBOX_APPEND = 4, 5, 6
INBOX_MAX = 2089
INBOX_LIMITS = {kind: INBOX_MAX for kind in (INBOX_LIST, INBOX_READ, INBOX_APPEND)}
INBOX_REQUEST = struct.Struct("<BI")
INBOX_LENGTH = struct.Struct("<I")
INBOX_WAIT = 4.0
INBOX_TEXT_MAX = 2048
WIRE_DELIMITER = 0x7E
WIRE_ESCAPE = 0x7D
WIRE_ESCAPED = frozenset((WIRE_DELIMITER ^ 0x20, WIRE_ESCAPE ^ 0x20))
WIRE_HEADER = struct.Struct("<BBQI")
WIRE_CHECK = struct.Struct("<I")
WIRE_MESSAGE = struct.Struct("<BH")
WIRE_REQUEST_MAX = 4096
WIRE_REPLY_MAX = 64 * 1024
WIRE_MESSAGES_MAX = 8
WIRE_ROLES = (None, "system", "user", "assistant")


def encode_frame(kind, request_id, payload):
    limits = {WIRE_REQUEST: WIRE_REQUEST_MAX, WIRE_SUCCESS: WIRE_REPLY_MAX, WIRE_REFUSED: 0}
    limits.update(INBOX_LIMITS)
    limits.update(TOOL_LIMITS)
    if kind not in limits or not 0 < request_id < 1 << 64 or len(payload) > limits[kind]:
        raise ValueError("invalid model frame")
    packet = WIRE_HEADER.pack(WIRE_VERSION, kind, request_id, len(payload)) + payload
    packet += WIRE_CHECK.pack(zlib.crc32(packet))
    out = bytearray((WIRE_DELIMITER,))
    for value in packet:
        if value in (WIRE_DELIMITER, WIRE_ESCAPE):
            out.extend((WIRE_ESCAPE, value ^ 0x20))
        else:
            out.append(value)
    out.append(WIRE_DELIMITER)
    return bytes(out)


class ModelFrames:
    def __init__(self, limits):
        self.limits = dict(limits)
        self.maximum = WIRE_HEADER.size + max(limits.values()) + WIRE_CHECK.size
        self.buffer = bytearray()
        self.opened = False
        self.escaped = False
        self.invalid = False

    def feed(self, data):
        for value in data:
            if value == WIRE_DELIMITER:
                frame = self._finish()
                self.buffer.clear()
                self.opened = True
                self.escaped = self.invalid = False
                if frame is not None:
                    yield frame
                continue
            if not self.opened or self.invalid:
                continue
            if self.escaped:
                self.escaped = False
                if value not in WIRE_ESCAPED:
                    self.invalid = True
                    continue
                value ^= 0x20
            elif value == WIRE_ESCAPE:
                self.escaped = True
                continue
            if len(self.buffer) == self.maximum:
                self.invalid = True
            else:
                self.buffer.append(value)

    def _finish(self):
        data = self.buffer
        if self.invalid or self.escaped or len(data) < WIRE_HEADER.size + WIRE_CHECK.size:
            return None
        version, kind, request_id, count = WIRE_HEADER.unpack_from(data)
        end = len(data) - WIRE_CHECK.size
        if (version != WIRE_VERSION or not request_id or kind not in self.limits or
                count > self.limits[kind] or count != end - WIRE_HEADER.size):
            return None
        if zlib.crc32(data[:end]) != WIRE_CHECK.unpack_from(data, end)[0]:
            return None
        return kind, request_id, bytes(data[WIRE_HEADER.size:end])


def decode_messages(payload):
    if not payload or len(payload) > WIRE_REQUEST_MAX or not 1 <= payload[0] <= WIRE_MESSAGES_MAX:
        raise ValueError("invalid model message array")
    messages = []
    at = 1
    for _ in range(payload[0]):
        if len(payload) - at < WIRE_MESSAGE.size:
            raise ValueError("truncated model message header")
        role, length = WIRE_MESSAGE.unpack_from(payload, at)
        at += WIRE_MESSAGE.size
        end = at + length
        if not 0 < role < len(WIRE_ROLES) or end > len(payload):
            raise ValueError("invalid model message")
        messages.append({"role": WIRE_ROLES[role], "content": payload[at:end].decode("utf-8")})
        at = end
    if at != len(payload):
        raise ValueError("unexpected model message data")
    return messages


def complete(port, model, prompt, timeout=DEFAULT_TIMEOUT):
    return complete_messages(port, model, [{"role": "user", "content": prompt}], timeout,
                             WIRE_TOKEN_LIMIT, WIRE_HTTP_MAX, WIRE_REPLY_MAX)


def complete_messages(port, model, messages, timeout, token_limit, http_limit, reply_limit, watch=None):
    """watch, if given, receives the interrupt function once connected."""
    deadline = time.monotonic() + timeout

    def remaining():
        left = deadline - time.monotonic()
        if left <= 0:
            raise TimeoutError("model HTTP request timed out")
        return left

    data = json.dumps({
        "model": model,
        "messages": messages,
        "max_tokens": token_limit,
        "stream": False,
    }).encode("utf-8")
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=remaining())
    expired = Event()
    timer = None
    try:
        conn.connect()
        sock = conn.sock

        def interrupt():
            expired.set()
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

        timer = Timer(remaining(), interrupt)
        timer.daemon = True
        timer.start()
        if watch is not None:
            watch(interrupt)
        conn.request("POST", "/v1/chat/completions", data,
                     {"Content-Type": "application/json", "Accept": "application/json"})
        with conn.getresponse() as response:
            if response.status != 200:
                raise ValueError("model HTTP request failed")
            body = response.read(http_limit + 1)
            remaining()
        if len(body) > http_limit:
            raise ValueError("model HTTP response too large")
        text = json.loads(body)["choices"][0]["message"]["content"]
        if not isinstance(text, str):
            raise ValueError("model result is not text")
        result = text.encode("utf-8")
        if len(result) > reply_limit:
            raise ValueError("model text too large")
        remaining()
        return result
    except (OSError, http.client.HTTPException) as exc:
        if expired.is_set():
            raise TimeoutError("model HTTP request timed out") from exc
        raise
    finally:
        if timer is not None:
            timer.cancel()
            timer.join()
        conn.close()


class GuestSession:
    """Tracks which guest boot the adapter is serving.

    The adapter and its pipes outlive a guest `reboot` inside one VM. Model
    and tool requests are numbered separately; either counter falling back
    or leaping (see tool_host.new_session) starts a new session. Work for
    an earlier session is interrupted and its replies are never sent.
    """

    def __init__(self):
        self.lock = Lock()
        self.current = 0
        self.last = {}
        self.stops = {}

    def observe(self, counter, request_id):
        """Return (session, whether this request started a new one)."""
        with self.lock:
            last = self.last.get(counter)
            renewed = last is not None and new_session(last, request_id)
            if renewed:
                self.current += 1
                self.last = {}
                stops, self.stops = self.stops, {}
                for stop in stops.values():
                    stop()
            self.last[counter] = request_id
            return self.current, renewed

    def watch(self, session, key, stop):
        with self.lock:
            if session != self.current:
                stop()
            else:
                self.stops[key] = stop

    def finish(self, session, key, send, *frame):
        """Send frame only if its session is still current."""
        with self.lock:
            if session == self.current:
                self.stops.pop(key, None)
                send(*frame)


def bridge_v2(source, sink, port, model, timeout=DEFAULT_TIMEOUT, inbox=None, tools=None):
    limits = {WIRE_REQUEST: WIRE_REQUEST_MAX}
    if inbox is not None:
        limits.update(inbox.reply_limits)
    limits.update({TOOL_REQUEST: TOOL_LIMITS[TOOL_REQUEST], CANCEL: 0})
    frames = ModelFrames(limits)
    slots = BoundedSemaphore(WIRE_CONCURRENT)
    write_lock = Lock()

    def send(kind, request_id, payload=b""):
        with write_lock:
            sink.write(encode_frame(kind, request_id, payload))
            sink.flush()

    guest = GuestSession()

    def handle(session, request_id, messages):
        key = object()
        try:
            try:
                reply = complete_messages(port, model, messages, timeout, WIRE_TOKEN_LIMIT,
                                          WIRE_HTTP_MAX, WIRE_REPLY_MAX,
                                          watch=lambda stop: guest.watch(session, key, stop))
            except (OSError, ValueError, http.client.HTTPException, KeyError, TypeError, IndexError, RecursionError):
                guest.finish(session, key, send, WIRE_REFUSED, request_id)
            else:
                guest.finish(session, key, send, WIRE_SUCCESS, request_id, reply)
        finally:
            slots.release()

    def observe(counter, request_id):
        session, renewed = guest.observe(counter, request_id)
        if renewed and tools is not None:
            tools.end_session()
        return session, renewed

    def dispatch_model(_kind, request_id, payload):
        session, renewed = observe("model", request_id)
        try:
            messages = decode_messages(payload)
        except ValueError:
            send(WIRE_REFUSED, request_id)
            return
        # An interrupted call from the previous session frees its slot promptly.
        if slots.acquire(timeout=1.0) if renewed else slots.acquire(blocking=False):
            workers.submit(handle, session, request_id, messages)
        else:
            send(WIRE_REFUSED, request_id)

    def dispatch_tool(kind, request_id, payload):
        if kind == TOOL_REQUEST:
            observe("tool", request_id)
        if tools is not None:
            tools.dispatch(kind, request_id, payload, send)
        elif kind == TOOL_REQUEST:
            send(TOOL_RESULT, request_id, bytes((NOT_OFFERED,)) + b"not-offered\n")

    dispatch = {WIRE_REQUEST: dispatch_model, TOOL_REQUEST: dispatch_tool, CANCEL: dispatch_tool}
    with ThreadPoolExecutor(max_workers=WIRE_CONCURRENT) as workers:
        if inbox is not None:
            dispatch.update({kind: inbox.deliver for kind in inbox.reply_limits})
            inbox.start(send)
        try:
            while part := source.read1(4096):
                for kind, request_id, payload in frames.feed(part):
                    dispatch[kind](kind, request_id, payload)
        finally:
            if inbox is not None:
                inbox.close()
            if tools is not None:
                tools.close()


def receive_exact(sock, count, deadline):
    data = bytearray()
    while len(data) < count:
        left = deadline - time.monotonic()
        if left <= 0:
            raise TimeoutError("inbox timed out")
        sock.settimeout(left)
        part = sock.recv(count-len(data))
        if not part:
            raise EOFError("inbox closed before reply")
        data.extend(part)
    return bytes(data)


class Inbox:
    reply_limits = INBOX_LIMITS

    def __init__(self, path):
        self.path = Path(path)
        parent = self.path.parent.stat()
        if not stat.S_ISDIR(parent.st_mode) or parent.st_uid != os.getuid() or parent.st_mode & 0o077:
            raise ValueError("inbox socket needs a private directory owned by this user (chmod 700)")
        self.reclaim_stale()
        self.listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.stop = Event()
        self.ready = Event()
        self.lock = Lock()
        self.ident = secrets.randbits(63)
        self.expected = None
        self.reply = None
        self.thread = None
        try:
            self.listener.bind(str(self.path))
        except OSError:
            self.listener.close()
            raise
        try:
            os.chmod(self.path, 0o600)
            self.listener.listen(4)
            self.listener.settimeout(.2)
        except OSError:
            self.listener.close()
            self.path.unlink(missing_ok=True)
            raise

    def reclaim_stale(self):
        """Remove a socket left by a host that was killed; keep anything else."""
        try:
            mode = self.path.lstat().st_mode
        except FileNotFoundError:
            return
        if not stat.S_ISSOCK(mode):
            return  # bind fails with "address in use"; never delete a regular file
        probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            probe.settimeout(.5)
            probe.connect(str(self.path))
        except ConnectionRefusedError:
            self.path.unlink()
        except OSError:
            pass
        finally:
            probe.close()

    def start(self, send):
        self.thread = Thread(target=self.serve, args=(send,), daemon=True)
        self.thread.start()

    def close(self):
        self.stop.set()
        self.ready.set()
        self.listener.close()
        self.path.unlink(missing_ok=True)
        if self.thread is not None:
            self.thread.join(timeout=.5)

    def deliver(self, kind, request_id, payload):
        with self.lock:
            if self.expected == (kind, request_id) and self.reply is None:
                self.reply = payload
                self.ready.set()

    def serve(self, send):
        while not self.stop.is_set():
            try:
                client, _ = self.listener.accept()
            except TimeoutError:
                continue
            except OSError:
                return
            with client:
                try:
                    self.serve_one(client, send)
                except (OSError, EOFError, ValueError):
                    pass

    def serve_one(self, client, send):
        deadline = time.monotonic() + 1
        kind, n = INBOX_REQUEST.unpack(receive_exact(client, INBOX_REQUEST.size, deadline))
        if not ((kind == INBOX_LIST and n == 0) or (kind == INBOX_READ and n == 16) or
                (kind == INBOX_APPEND and 8 < n <= 8 + INBOX_TEXT_MAX)):
            raise ValueError("invalid inbox request")
        payload = receive_exact(client, n, deadline)
        self.ident += 1
        with self.lock:
            self.ready.clear()
            self.expected = (kind, self.ident)
            self.reply = None
        try:
            send(kind, self.ident, payload)
            if not self.ready.wait(INBOX_WAIT):
                return
            with self.lock:
                reply = self.reply
            if reply is not None:
                client.settimeout(.5)
                client.sendall(INBOX_LENGTH.pack(len(reply)) + reply)
        finally:
            with self.lock:
                self.expected = self.reply = None


def open_fifo(path, flags, mode):
    if not stat.S_ISFIFO(os.stat(path, follow_symlinks=False).st_mode):
        raise ValueError(f"{path} is not a FIFO")
    fd = os.open(path, flags | os.O_NOFOLLOW)
    try:
        if not stat.S_ISFIFO(os.fstat(fd).st_mode):
            raise ValueError(f"{path} is not a FIFO")
        return os.fdopen(fd, mode)
    except BaseException:
        os.close(fd)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pipe", required=True, help="base path of private COM2 .in and .out FIFOs")
    parser.add_argument("--port", type=int, required=True, help="model HTTP port on 127.0.0.1")
    parser.add_argument("--model", required=True, help="operator-selected local model")
    parser.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT,
                        help=f"seconds to wait for each model reply (default {DEFAULT_TIMEOUT}); "
                             "keep it below Eidolon's model.wait_seconds")
    parser.add_argument("--inbox-socket", help="opt in to operator inbox on this private Unix socket")
    parser.add_argument("--tools", help="opt in to a pinned host tool configuration")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or not args.model:
        parser.error("port must be 1..65535 and model must not be empty")
    if not 1 <= args.timeout <= MAX_TIMEOUT:
        parser.error(f"timeout must be 1..{MAX_TIMEOUT} seconds")
    try:
        tools = ToolHost(args.tools) if args.tools else None
        with (open_fifo(args.pipe + ".out", os.O_RDONLY, "rb") as source,
              open_fifo(args.pipe + ".in", os.O_WRONLY, "wb") as sink):
            inbox = Inbox(args.inbox_socket) if args.inbox_socket else None
            bridge_v2(source, sink, args.port, args.model, args.timeout, inbox, tools)
    except KeyboardInterrupt:
        return 130
    except (OSError, ValueError, TypeError) as exc:
        print(f"model host: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
