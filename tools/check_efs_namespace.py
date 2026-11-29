#!/usr/bin/env python3
"""Check the independent inspector against the C namespace fixture image."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
from contextlib import redirect_stderr
from io import StringIO
from unittest.mock import patch

import inspect_efs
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
        for mode in (None, 1):
            old = dict(pins[2])
            if mode is not None:
                old.update(namespace_mode=mode, next_object_locator=pinned["next_object_locator"])
            good = dict(old, slot=0)
            bad = dict(old, slot=1, files={})
            quarantine_pins([good, bad], [old, pinned])
            assert good["valid"] and not bad["valid"]
            # Once the live bank rotates out, neither conflicting pin wins.
            pair = [dict(old, slot=0), dict(old, slot=1, files={})]
            quarantine_pins(pair, [pinned, prior])
            assert not any(pin["valid"] for pin in pair)
        for tree, path, expected in (
            (pins[2], "/work/data", b"original"),
            (pinned, "/moved/alias", b"updated!"),
            (prior, "/moved/renamed", b"stream!"),
        ):
            output = Path(tmp) / f"generation-{tree['generation']}"
            export(f, tree["files"][path], output)
            assert output.read_bytes() == expected
        output = Path(tmp) / "cli-export"
        args = ["inspect_efs.py", str(image), "--generation", "2",
                "--extract", "/work/data", "--output", str(output)]
        with patch.object(sys, "argv", args), patch("builtins.print"):
            inspect_efs.main()
        assert output.read_bytes() == b"original"
        output.unlink()
        reason = "valid banks disagree on identity or generation sequence"
        rejected = dict(report, selected=None, selection_reason=reason)
        with patch.object(sys, "argv", args), patch.object(inspect_efs, "evaluate", return_value=rejected):
            err = StringIO()
            with redirect_stderr(err):
                try:
                    inspect_efs.main()
                except SystemExit as exc:
                    assert exc.code == 2
                else:
                    raise AssertionError("explicit extraction bypassed volume rejection")
            assert reason in err.getvalue() and not output.exists()
    print("EFS namespace inspector: independent aliases, shared extents, old and new pins, cold export PASS")


if __name__ == "__main__":
    main()
