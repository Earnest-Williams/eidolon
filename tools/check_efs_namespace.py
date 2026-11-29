#!/usr/bin/env python3
"""Check the independent inspector against the C namespace fixture image."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys

from inspect_efs import evaluate, export, namespace_agrees, quarantine_pins


def main():
    image = Path(sys.argv[1])
    with image.open("rb") as f, TemporaryDirectory(prefix="eidolon-namespace-") as tmp:
        report = evaluate(f)
        assert report["selected"] == 5 and not report["pin_quarantine"]
        banks = {b["generation"]: b for b in report["banks"] if b["valid"]}
        pins = {p["generation"]: p for p in report["pins"] if p["valid"]}
        assert set(banks) == {4, 5} and set(pins) == {2, 3}
        prior, pinned = banks[4], pins[3]
        assert not pins[2].get("namespace") and "object_id" not in pins[2]["files"]["/work/data"]
        assert all(b["namespace_mode"] == 2 for b in (prior, banks[5], pinned))
        for tree in (prior, pinned):
            a, b = (tree["files"][f"/moved/{x}"] for x in ("alias", "renamed"))
            assert a == b and a["parent_id"] == tree["files"]["/moved"]["object_id"]
            assert len(tree["allocated"]) == a["extent_count"] == 1
        assert len({b["root_object_id"] for b in (prior, banks[5], pinned)}) == 1
        identity = pinned["files"]["/moved/alias"]["object_id"]
        latest = banks[5]["files"]["/moved/alias"]
        assert prior["files"]["/moved/alias"]["object_id"] == identity
        assert len(bytes.fromhex(identity)) == 16 and latest["object_id"] != identity and latest["size"] == 0
        # Exercise the inspector's decision on decoded metadata, without
        # writing to the fixture. Relocated copies agree; different identities
        # or bindings for a generation cannot be offered as readable pins.
        matching = dict(prior, slot=0)
        mismatch = dict(prior, slot=1, files={})
        assert namespace_agrees(matching, prior) and not namespace_agrees(mismatch, prior)
        quarantine_pins([matching, mismatch], [prior, banks[5]])
        assert matching["valid"] and not mismatch["valid"]
        assert namespace_agrees(pins[2], pinned)  # pre-activation pin stays readable
        for tree, path, expected in (
            (pins[2], "/work/data", b"original"),
            (pinned, "/moved/alias", b"updated!"),
            (prior, "/moved/renamed", b"stream!"),
        ):
            output = Path(tmp) / f"generation-{tree['generation']}"
            export(f, tree["files"][path], output)
            assert output.read_bytes() == expected
    print("EFS namespace inspector: independent aliases, shared extents, old and new pins, cold export PASS")


if __name__ == "__main__":
    main()
