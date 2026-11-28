#!/usr/bin/env python3
"""Host regression tests for the plan ingestion boundary."""
import json

from build_plan import BASE, BLOCK, PROFILE, PREFIX, decode, extract

plan = {"cells": list(BASE) + [BLOCK], "profile": PROFILE, "schema": 1}
wire = json.dumps(plan, sort_keys=True, separators=(",", ":")).encode("ascii")
good = PREFIX + wire + b"\r\n"
assert decode(b"firmware chatter\r\n" + good) == (wire, plan)


def reject(log):
    try:
        decode(log)
    except ValueError:
        return
    raise AssertionError(f"accepted invalid input: {log!r}")


for log in (b"", good + good, good[:-2], good.replace(b'":1', b'":true'),
            good.replace(b'":1', b'":2'), good.replace(b'":1', b'":1,"schema":1'),
            good.replace(b'":1', b'": 1'), good.replace(b'":1', b'":1,"bdf":"00:06.0"'),
            good.replace(PROFILE.encode(), b"unrecognized"),
            good.replace(BLOCK.encode(), b"untrusted-recipe"),
            PREFIX + b"["*513 + b"\n",
            good.replace(BLOCK.encode()+b'"', (BLOCK+'","'+BLOCK+'"').encode())):
    reject(log)
done = b"EIDOLON_PCI_DONE functions=0005 selected=0001\r\n"
assert extract(good + done) == wire
for log in (good, done + good, good + done + done, good + done[:-2],
            b"firmware chatter containing " + good + done + good):
    try:
        extract(log)
    except ValueError:
        continue
    raise AssertionError(f"accepted incomplete or ambiguous scan: {log!r}")
print("build-plan reader: canonical input and malformed-record rejection PASS")
