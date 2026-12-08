#!/usr/bin/env python3
"""Execute explicitly offered Eidolon jobs in a private Linux namespace."""

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import selectors
import signal
import struct
import subprocess
import sys
import tempfile
from threading import Event, Lock, Thread
import time

REQUEST, RESULT, CANCEL = 7, 8, 9
OK, FAILED, TIMEOUT, NOT_OFFERED, BAD_REQUEST, BUSY, UNAVAILABLE = range(2, 9)
PATCH_MAX = 65536
LOG_MAX = 32768
SECONDS_MAX = 300
# The guest numbers each link's requests from a random per-boot base in bits
# 32-61 and adds one per request, so an ID that falls back or leaps marks a
# guest rebooted in place behind an adapter that kept running.
SESSION_JUMP = 1 << 31


def new_session(last: int, request_id: int) -> bool:
    return request_id <= last or request_id - last > SESSION_JUMP
HEADER = struct.Struct("<BBI40s")
LIMITS = {REQUEST: HEADER.size + 63 + PATCH_MAX, RESULT: 1 + LOG_MAX, CANCEL: 0}
NAMES = {1: "lub-test", 2: "boot"}
PROFILES = {1: {"fixed-point", "differential"}, 2: {"q35-seed"}}
PINS = re.compile(r"[0-9a-f]{40}")
SAFE_ENV = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_CONFIG_GLOBAL": "/dev/null", "GIT_NO_REPLACE_OBJECTS": "1"}
MOUNTS = ("/usr/bin", "/usr/lib", "/usr/lib64", "/usr/include", "/usr/share", "/lib",
          "/lib64", "/bin", "/sbin")
START = b"EIDOLON_TOOL_SANDBOX_READY\n"
TRUNCATED = b"\n[transcript truncated]\n"


@dataclass(frozen=True)
class Offer:
    repo: Path
    pin: str
    profiles: frozenset
    seconds: int


@dataclass(frozen=True)
class Job:
    tool: int
    profile: str
    pin: str
    seconds: int
    patch: bytes

    @classmethod
    def decode(cls, payload):
        if len(payload) < HEADER.size:
            raise ValueError("short request")
        kind, size, seconds, rev = HEADER.unpack_from(payload)
        at = HEADER.size + size
        if not 1 <= size <= 63 or len(payload) < at or len(payload) - at > PATCH_MAX:
            raise ValueError("invalid profile or patch length")
        if not 1 <= seconds <= SECONDS_MAX:
            raise ValueError("invalid timeout")
        pin = rev.decode("ascii")
        profile = payload[HEADER.size:at].decode("ascii")
        if not PINS.fullmatch(pin) or not re.fullmatch(r"[a-z0-9-]+", profile):
            raise ValueError("invalid pin or profile")
        return cls(kind, profile, pin, seconds, payload[at:])


class Interrupted(Exception):
    pass


class Transcript:
    def __init__(self):
        self.data = bytearray()
        self.truncated = False

    def add(self, data):
        count = LOG_MAX - len(self.data)
        self.data += data[:count]
        self.truncated |= len(data) > count

    def result(self, status, label):
        header = (label + "\n").encode()
        available = LOG_MAX - len(header)
        data = self.data
        if len(data) > available or self.truncated:
            return bytes((status,)) + header + bytes(data[:available-len(TRUNCATED)]) + TRUNCATED
        return bytes((status,)) + header + bytes(data)


def stopped(deadline, cancel):
    return cancel.is_set() or time.monotonic() >= deadline


def supervise(argv, deadline, cancel, *, transcript, output=None):
    if stopped(deadline, cancel):
        raise Interrupted
    with subprocess.Popen(argv, env=SAFE_ENV, cwd="/", stdin=subprocess.DEVNULL,
                          stdout=output if output is not None else subprocess.PIPE,
                          stderr=subprocess.PIPE if output is not None else subprocess.STDOUT,
                          start_new_session=True) as process:
        pipe = process.stderr if output is not None else process.stdout
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(pipe, selectors.EVENT_READ)
                while selector.get_map() or process.poll() is None:
                    if stopped(deadline, cancel):
                        raise Interrupted
                    if not selector.get_map():
                        cancel.wait(.05)
                        continue
                    for key, _ in selector.select(.05):
                        chunk = os.read(key.fd, 8192)
                        if chunk:
                            transcript.add(chunk)
                        else:
                            selector.unregister(pipe)
                return process.wait()
        finally:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass


def sandbox(archive, patch, job):
    argv = ["/usr/bin/bwrap", "--unshare-all", "--unshare-user", "--disable-userns",
            "--die-with-parent", "--new-session", "--cap-drop", "ALL", "--clearenv",
            "--setenv", "PATH", "/usr/bin:/bin", "--setenv", "LC_ALL", "C",
            "--setenv", "HOME", "/tmp", "--setenv", "TMPDIR", "/tmp",
            "--setenv", "GIT_CONFIG_NOSYSTEM", "1", "--setenv", "GIT_CONFIG_GLOBAL", "/dev/null",
            "--proc", "/proc", "--dev", "/dev", "--size", str(256 << 20), "--tmpfs", "/tmp",
            "--size", str(512 << 20), "--tmpfs", "/work"]
    for mount in MOUNTS:
        if os.path.islink(mount):
            argv += ["--symlink", os.readlink(mount), mount]
        elif os.path.isdir(mount):
            argv += ["--ro-bind", mount, mount]
    for source, name in ((archive, "tree.tar"), (patch, "patch"),
                         (Path(__file__).with_name("tool_worker.py").resolve(), "worker.py")):
        argv += ["--ro-bind", str(source), "/input/" + name]
    return argv + ["--chdir", "/work", "--", "/usr/bin/prlimit", "--as=1610612736",
                   "--nproc=128", "--nofile=128", "--fsize=268435456", "--core=0",
                   "/usr/bin/python3", "-I", "/input/worker.py", str(job.tool), job.profile]


class ToolHost:
    def __init__(self, config):
        raw = json.loads(Path(config).read_text())
        if not isinstance(raw, dict) or set(raw) != {"host", "tools"} or not isinstance(raw["tools"], dict):
            raise ValueError("invalid tool configuration")
        self.name = raw["host"]
        if not isinstance(self.name, str) or not re.fullmatch(r"[A-Za-z0-9._-]{1,63}", self.name):
            raise ValueError("invalid host label")
        self.offers = {}
        by_name = {name: kind for kind, name in NAMES.items()}
        for name, value in raw["tools"].items():
            if name not in by_name or not isinstance(value, dict) or set(value) != {
                    "repo", "pin", "profiles", "max_seconds"}:
                raise ValueError("invalid tool offer")
            kind = by_name[name]
            repo = Path(value["repo"])
            if not repo.is_absolute():
                raise ValueError("tool repository path must be absolute")
            repo = repo.resolve(strict=True)
            if not repo.is_dir() or any(repo.is_relative_to(m) for m in MOUNTS):
                raise ValueError("tool repository must not be visible inside the sandbox")
            pin = value["pin"]
            profiles = value["profiles"]
            maximum = value["max_seconds"]
            if (not isinstance(pin, str) or not PINS.fullmatch(pin) or
                    not isinstance(profiles, list) or not profiles or
                    not all(isinstance(p, str) and p in PROFILES[kind] for p in profiles) or
                    type(maximum) is not int or not 1 <= maximum <= SECONDS_MAX):
                raise ValueError("invalid tool pin, profile or time limit")
            self.offers[kind] = Offer(repo, pin, frozenset(profiles), maximum)
        self.guard = Lock()
        self.active = None
        self.last_id = 0
        self.closing = False

    def inventory(self):
        return {"host": self.name, "authority": "submit-and-read; no host checkout or network access",
                "tools": {NAMES[k]: {"pin": v.pin, "profiles": sorted(v.profiles),
                                     "max_seconds": v.seconds}
                          for k, v in sorted(self.offers.items())}}

    def dispatch(self, kind, request_id, payload, send):
        with self.guard:
            if kind == CANCEL:
                if self.active is not None and request_id == self.active[0]:
                    self.active[1].set()
                return
            if self.closing:
                return
            if self.last_id and new_session(self.last_id, request_id):
                self._end_session()
            self.last_id = request_id
            try:
                job = Job.decode(payload)
            except ValueError:
                result = bytes((BAD_REQUEST,)) + b"bad-request\n"
            else:
                offer = self.offers.get(job.tool)
                if (offer is None or job.profile not in offer.profiles or job.pin != offer.pin):
                    result = bytes((NOT_OFFERED,)) + b"not-offered\n"
                elif self.active is not None:
                    result = bytes((BUSY,)) + b"busy\n"
                else:
                    cancel = Event()
                    deadline = time.monotonic() + min(job.seconds, offer.seconds)
                    worker = Thread(target=self.finish, args=(request_id, job, offer, deadline, cancel, send))
                    self.active = request_id, cancel, worker
                    worker.start()
                    return
        send(RESULT, request_id, result)

    def end_session(self):
        """Cancel the previous guest session's job; it sends no result."""
        with self.guard:
            self._end_session()

    def _end_session(self):
        if self.active is not None:
            self.active[1].set()
            self.active = None

    def finish(self, request_id, job, offer, deadline, cancel, send):
        log = Transcript()
        result = log.result(UNAVAILABLE, "sandbox-unavailable")
        try:
            with tempfile.TemporaryDirectory(prefix="eidolon-tool-") as directory:
                root = Path(directory)
                archive, patch = root/"tree.tar", root/"patch"
                patch.write_bytes(job.patch)
                with archive.open("wb") as out:
                    code = supervise(["/usr/bin/git", "-C", str(offer.repo), "archive", "--format=tar",
                                      offer.pin], deadline, cancel, transcript=log, output=out)
                if code:
                    result = log.result(UNAVAILABLE, "pinned-source-unavailable")
                else:
                    log = Transcript()
                    code = supervise(sandbox(archive, patch, job), deadline, cancel, transcript=log)
                    if not log.data.startswith(START):
                        result = log.result(UNAVAILABLE, "sandbox-unavailable")
                    else:
                        del log.data[:len(START)]
                        result = log.result(OK if code == 0 else FAILED, f"exit={code}")
        except Interrupted:
            if log.data.startswith(START):
                del log.data[:len(START)]
            result = log.result(TIMEOUT, "timeout")
        except (OSError, ValueError):
            result = log.result(UNAVAILABLE, "sandbox-unavailable")
        finally:
            self._finished(cancel, request_id, result, send)

    def _finished(self, cancel, request_id, result, send):
        if result[0] == TIMEOUT:
            print(f"host tool request {request_id}: timeout", file=sys.stderr, flush=True)
        with self.guard:
            if self.active is not None and self.active[1] is cancel:
                self.active = None
            if cancel.is_set():
                return
            try:
                send(RESULT, request_id, result)
            except OSError:
                pass

    def close(self):
        with self.guard:
            self.closing = True
            active = self.active
            if active:
                active[1].set()
        if active:
            active[2].join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(ToolHost(args.config).inventory(), sort_keys=True, indent=2))
    except (OSError, ValueError, TypeError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
