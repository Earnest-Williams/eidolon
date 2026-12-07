#!/usr/bin/env python3
"""Bridge private QEMU COM2 pipes to a local chat-completions server."""

import argparse
import http.client
import json
import os
import stat
import struct
import sys
import time

REQUEST = struct.Struct("<4sH")
REPLY = struct.Struct("<4sBH")
MAX_PROMPT = 512
MAX_REPLY = 1024
MAX_HTTP = 65536
# Seconds to wait for the model. Keep it below Eidolon's own wait
# (model.wait_seconds, 300 by default): a reply that arrives after Eidolon
# has given up disables the link until the VM restarts.
DEFAULT_TIMEOUT = 240
MAX_TIMEOUT = 3600


def read_exact(wire, count, allow_eof=False):
    data = bytearray()
    while len(data) < count:
        part = wire.read(count - len(data))
        if not part:
            if allow_eof and not data:
                return None
            raise ValueError("truncated model frame")
        data.extend(part)
    return bytes(data)


def complete(port, model, prompt, timeout=DEFAULT_TIMEOUT):
    """One completion, within timeout seconds from request to last byte."""
    deadline = time.monotonic() + timeout

    def remaining():
        left = deadline - time.monotonic()
        if left <= 0:
            raise TimeoutError("model HTTP request timed out")
        return left

    data = json.dumps({
        "model": model,
        "messages": [{"role": "user", "content": prompt}],
        "max_tokens": 128,
        "stream": False,
    }).encode("utf-8")
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=remaining())
    try:
        conn.request("POST", "/v1/chat/completions", data,
                     {"Content-Type": "application/json", "Accept": "application/json"})
        # The connection hands its socket to the response; keep a name for it.
        sock = conn.sock
        sock.settimeout(remaining())
        with conn.getresponse() as response:
            if response.status != 200:
                raise ValueError("model HTTP request failed")
            # The body may arrive in pieces; the limit covers all of them.
            body = bytearray()
            while len(body) <= MAX_HTTP and not response.isclosed():
                sock.settimeout(remaining())
                part = response.read1(MAX_HTTP + 1 - len(body))
                if not part:
                    break
                body.extend(part)
        if len(body) > MAX_HTTP:
            raise ValueError("model HTTP response too large")
        text = json.loads(body)["choices"][0]["message"]["content"]
        if not isinstance(text, str):
            raise ValueError("model result is not text")
        result = text.encode("utf-8")
        if len(result) > MAX_REPLY:
            raise ValueError("model text too large")
        return result
    finally:
        conn.close()


def bridge(source, sink, port, model, timeout=DEFAULT_TIMEOUT):
    tail = b""
    for _ in range(MAX_HTTP):
        part = source.read(1)
        if not part:
            return
        tail = (tail + part)[-4:]
        if tail == b"EIMH":
            break
    else:
        raise ValueError("COM2 did not send a model greeting")
    sink.write(b"EIMA")
    sink.flush()
    while True:
        header = read_exact(source, REQUEST.size, allow_eof=True)
        if header is None:
            return
        magic, count = REQUEST.unpack(header)
        if magic != b"EIMQ" or not 1 <= count <= MAX_PROMPT:
            raise ValueError("invalid model request header")
        payload = read_exact(source, count)
        try:
            result = complete(port, model, payload.decode("utf-8"), timeout)
            status = 0
        except (OSError, ValueError, http.client.HTTPException, KeyError, TypeError, IndexError, RecursionError):
            status, result = 1, b""
        sink.write(REPLY.pack(b"EIMR", status, len(result)) + result)
        sink.flush()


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
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or not args.model:
        parser.error("port must be 1..65535 and model must not be empty")
    if not 1 <= args.timeout <= MAX_TIMEOUT:
        parser.error(f"timeout must be 1..{MAX_TIMEOUT} seconds")
    try:
        with (open_fifo(args.pipe + ".out", os.O_RDONLY, "rb") as source,
              open_fifo(args.pipe + ".in", os.O_WRONLY, "wb") as sink):
            bridge(source, sink, args.port, args.model, args.timeout)
    except (OSError, ValueError) as exc:
        print(f"model host: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
