"""Host-only checks of the inbox: a stale socket, and follow outliving a quiet guest and a failing notifier.

A fake inbox socket stands in for model_host.py: it first closes requests
without a reply, as model_host does when Eidolon does not answer within
its wait (booting, or busy in a long operation), then serves two entries.
The notifier fails for the first entry. follow must print both.
"""

import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tools"))
from model_host import INBOX_LENGTH, INBOX_LIST, INBOX_READ, INBOX_REQUEST, Inbox  # noqa: E402

ENTRY = struct.Struct("<QQ16sII")


def require(ok, detail):
    if not ok:
        raise RuntimeError(detail)


def serve(listener, quiet, entries, stop, names=("colleague",), quiet_after=None):
    """Answer list and read. quiet requests in a row go unanswered first, and
    again after the entry with sequence quiet_after has been served; each
    list after an outage returns the next name in names."""
    reads = lists = 0
    silent = quiet
    served = 0
    while not stop.is_set():
        try:
            client, _ = listener.accept()
        except socket.timeout:
            continue
        with client:
            client.settimeout(2)
            kind, n = INBOX_REQUEST.unpack(client.recv(INBOX_REQUEST.size))
            payload = client.recv(n) if n else b""
            if silent:
                silent -= 1
                continue  # no reply: what model_host does after its wait expires
            if kind == INBOX_LIST:
                name = names[min(lists, len(names)-1)].encode()
                lists += 1
                reply = b"\0" + struct.pack("<QB", 1, len(name)) + name
            else:
                require(kind == INBOX_READ, kind)
                reads += 1
                _, after = struct.unpack("<QQ", payload)
                reply = b"\0"
                for sequence, text in entries:
                    if sequence > after:
                        raw = text.encode()
                        reply += ENTRY.pack(sequence, 0, bytes(16), 1, len(raw)) + raw
                        served = sequence
                        break
                if quiet_after is not None and served == quiet_after:
                    quiet_after = None
                    silent = quiet
            client.sendall(INBOX_LENGTH.pack(len(reply)) + reply)


def follower(path, marker, notifier, log):
    return subprocess.Popen([sys.executable, "tools/eidolon_inbox.py", "--socket", str(path),
                             "follow", "1", "--after", "3", "--notify", sys.executable, "-c",
                             notifier, str(marker)],
                            cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)


def changed_name():
    """After an outage, a different name for the ID ends follow."""
    with tempfile.TemporaryDirectory(prefix="eid-inbox-rename-") as temp:
        path = Path(temp)/"inbox.sock"
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(str(path))
        listener.listen(4)
        listener.settimeout(.1)
        stop = threading.Event()
        server = threading.Thread(target=serve, args=(listener, 2, [(4, "first"), (5, "second")], stop,
                                                      ("colleague", "other"), 4), daemon=True)
        server.start()
        with (Path(temp)/"follow.err").open("w") as log:
            follow = follower(path, Path(temp)/"n", "import sys; sys.stdin.read()", log)
            try:
                out, _ = follow.communicate(timeout=30)
            finally:
                if follow.poll() is None:
                    follow.kill()
        err = (Path(temp)/"follow.err").read_text()
        stop.set()
        server.join(timeout=2)
        listener.close()
        texts = [json.loads(x)["text"] for x in out.splitlines()]
        require(follow.returncode == 1 and texts == ["first"] and "different conversation" in err,
                (follow.returncode, texts, err))


def stale_socket():
    """A socket file left by a killed model_host.py does not block the next start,
    but a socket another host is still serving does."""
    with tempfile.TemporaryDirectory(prefix="eid-inbox-stale-") as temp:
        Path(temp).chmod(0o700)
        path = Path(temp)/"inbox.sock"
        dead = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        dead.bind(str(path))
        dead.close()  # killed without unlinking
        require(path.exists(), "fixture did not leave a socket file")
        first = Inbox(path)
        try:
            try:
                Inbox(path)
            except OSError:
                pass
            else:
                raise RuntimeError("a live inbox socket was replaced")
        finally:
            first.close()
        other = Path(temp)/"not-a-socket"
        other.write_text("keep")
        try:
            Inbox(other)
        except OSError:
            require(other.read_text() == "keep", "a regular file was removed")
        else:
            raise RuntimeError("a regular file was replaced by the inbox socket")


def main():
    stale_socket()
    changed_name()
    with tempfile.TemporaryDirectory(prefix="eid-inbox-follow-") as temp:
        path = Path(temp)/"inbox.sock"
        marker = Path(temp)/"notified"
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(str(path))
        listener.listen(4)
        listener.settimeout(.1)
        stop = threading.Event()
        server = threading.Thread(target=serve, args=(listener, 3, [(4, "first"), (5, "second")], stop),
                                  daemon=True)
        server.start()
        # The notifier fails the first time and records the second entry.
        notifier = ("import pathlib, sys; m = pathlib.Path(sys.argv[1]); data = sys.stdin.read()\n"
                    "if not m.exists(): m.write_text(''); sys.exit(3)\n"
                    "m.write_text(data)")
        log = (Path(temp)/"follow.err").open("w")
        follow = follower(path, marker, notifier, log)
        try:
            lines = []
            deadline = time.monotonic() + 30
            while len(lines) < 2:
                require(follow.poll() is None,
                        f"follow exited {follow.returncode}: {Path(log.name).read_text()}")
                require(time.monotonic() < deadline, "follow printed too little")
                line = follow.stdout.readline()
                if line:
                    lines.append(json.loads(line))
            require([x["text"] for x in lines] == ["first", "second"], lines)
            while not marker.exists() or "second" not in marker.read_text():
                require(time.monotonic() < deadline, "second notification lost")
                time.sleep(.05)
        finally:
            follow.terminate()
            follow.wait(timeout=5)
            stop.set()
            server.join(timeout=2)
            listener.close()
    print("inbox host: stale socket reclaimed, live socket kept; follow survives unanswered "
          "requests and a failing notifier, and stops if the ID names another conversation PASS")


if __name__ == "__main__":
    main()
