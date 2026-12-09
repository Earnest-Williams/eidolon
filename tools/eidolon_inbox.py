#!/usr/bin/env python3
"""Read and reply to Eidolon conversations from the Linux host."""

import argparse
import json
import socket
import struct
import subprocess
import sys
import time

from model_host import (INBOX_APPEND, INBOX_LENGTH, INBOX_LIST, INBOX_MAX, INBOX_READ,
                        INBOX_REQUEST, INBOX_TEXT_MAX, INBOX_WAIT, receive_exact)

U64 = struct.Struct("<Q")
PAIR = struct.Struct("<QQ")
LIST_ITEM = struct.Struct("<QB")
ENTRY = struct.Struct("<QQ16sII")
ERRORS = {
    1: "storage I/O error; publication may be uncertain",
    2: "conversation store invalid",
    3: "invalid conversation request or cursor",
    4: "conversation not found",
    7: "conversation store full or request exceeds a limit",
    8: "storage unavailable or draft pending",
}
AUTHORS = {1: ("agent", "sandbox"), 2: ("operator", "console"), 3: ("operator", "host"),
           4: ("publication", "controller")}


def request(path, kind, payload=b""):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(1)
        sock.connect(path)
        sock.sendall(INBOX_REQUEST.pack(kind, len(payload)) + payload)
        deadline = time.monotonic() + INBOX_WAIT + 2
        size, = INBOX_LENGTH.unpack(receive_exact(sock, INBOX_LENGTH.size, deadline))
        if not 0 < size <= INBOX_MAX:
            raise ValueError("invalid inbox response size")
        response = receive_exact(sock, size, deadline)
    if response[0]:
        raise ValueError(ERRORS.get(response[0], f"guest refused request (rc={response[0]})"))
    return response[1:]


def conversations(path):
    data = request(path, INBOX_LIST)
    at = 0
    ids = set()
    while at < len(data):
        if len(data)-at < LIST_ITEM.size:
            raise ValueError("truncated conversation list")
        ident, n = LIST_ITEM.unpack_from(data, at)
        at += LIST_ITEM.size
        if not ident or ident in ids or not 0 < n <= 32 or n > len(data)-at:
            raise ValueError("invalid conversation list entry")
        ids.add(ident)
        yield ident, data[at:at+n].decode("ascii")
        at += n


def read_entry(path, ident, after):
    data = request(path, INBOX_READ, PAIR.pack(ident, after))
    if not data:
        return None
    if len(data) < ENTRY.size:
        raise ValueError("truncated conversation entry")
    sequence, utc_ns, executable, source, n = ENTRY.unpack_from(data)
    if sequence <= after or source not in AUTHORS or not 0 < n <= INBOX_TEXT_MAX or len(data) != ENTRY.size+n:
        raise ValueError("invalid conversation entry")
    author, origin = AUTHORS[source]
    raw = data[ENTRY.size:]
    result = {"sequence": sequence, "utc_ns": utc_ns, "author": author,
              "origin": origin, "text": raw.decode("utf-8", errors="replace")}
    if result["text"].encode("utf-8") != raw:
        result["text_hex"] = raw.hex()
    if author in ("agent", "publication"):
        result["executable"] = executable.hex()
    return result


def name_of(path, ident):
    for found, name in conversations(path):
        if found == ident:
            return name
    raise ValueError("conversation not found")


def notify_entry(notify, line):
    """Run the notifier; its failure is reported, not fatal to follow."""
    try:
        subprocess.run(notify, input=line+"\n", text=True, timeout=5, check=True)
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"eidolon inbox: notification failed: {exc}", file=sys.stderr, flush=True)


def show(path, ident, after, follow=False, notify=None):
    quiet = 0.0
    expected = None
    check = follow
    while True:
        try:
            if check:
                # After an outage the guest may have restarted on another
                # volume; continue only if the ID still names the same
                # conversation.
                current = name_of(path, ident)
                if expected is None:
                    expected = current
                elif current != expected:
                    raise ValueError(f"conversation {ident} is now {current!r}, not {expected!r}; "
                                     "stopped instead of following a different conversation")
                check = False
            entry = read_entry(path, ident, after)
        except (EOFError, OSError) as exc:
            # The socket is missing or Eidolon did not answer in time: the
            # guest is booting or busy, or the adapter is restarting. follow
            # waits it out; a guest refusal (ValueError) still ends it.
            if not follow:
                raise
            if not quiet:
                print(f"eidolon inbox: waiting for Eidolon ({exc})", file=sys.stderr, flush=True)
            quiet = min(max(quiet*2, .5), 5.0)
            check = True
            time.sleep(quiet)
            continue
        quiet = 0.0
        if entry is None:
            if not follow:
                return
            time.sleep(.2)
            continue
        after = entry["sequence"]
        line = json.dumps(entry, ensure_ascii=True)
        print(line, flush=True)
        if notify and entry["author"] == "agent":
            notify_entry(notify, line)


def positive_id(arg):
    value = int(arg)
    if not 0 < value < 1 << 64:
        raise argparse.ArgumentTypeError("ID must be a positive 64-bit integer")
    return value


def cursor(arg):
    value = int(arg)
    if not 0 <= value < 1 << 64:
        raise argparse.ArgumentTypeError("sequence must be an unsigned 64-bit integer")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socket", required=True, help="model_host.py inbox socket on the Linux host")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list")
    for name in ("show", "follow", "reply"):
        sub = commands.add_parser(name)
        sub.add_argument("id", type=positive_id)
        if name == "reply":
            sub.add_argument("text")
        else:
            sub.add_argument("--after", type=cursor, default=0)
        if name == "follow":
            sub.add_argument("--notify", nargs=argparse.REMAINDER, metavar="COMMAND",
                             help="fixed command and arguments; each agent entry is JSON on stdin, not shell input")
    args = parser.parse_args()
    try:
        if args.command == "list":
            for ident, name in conversations(args.socket):
                print(ident, json.dumps(name, ensure_ascii=True))
        elif args.command == "reply":
            data = args.text.encode("utf-8")
            if not 0 < len(data) <= INBOX_TEXT_MAX:
                raise ValueError(f"reply must be 1..{INBOX_TEXT_MAX} UTF-8 bytes")
            response = request(args.socket, INBOX_APPEND, U64.pack(args.id)+data)
            if len(response) != U64.size or not U64.unpack(response)[0]:
                raise ValueError("invalid append acknowledgement; use show before retrying")
            print(f"recorded {U64.unpack(response)[0]}")
        else:
            show(args.socket, args.id, args.after, args.command == "follow", getattr(args, "notify", None))
    except KeyboardInterrupt:
        return 130
    except (EOFError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"eidolon inbox: {exc}", file=sys.stderr)
        if args.command == "reply" and isinstance(exc, (EOFError, OSError)):
            print("Reply was not acknowledged; use show before retrying.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
