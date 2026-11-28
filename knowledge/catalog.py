"""Inspect boot evidence. Eligibility is by declared services, not CPU names."""
import argparse
import json
from hashlib import sha256
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KNOWN = {"console.hex16", "arith.u16-wrap", "capsule.eid-v1"}
REQUIRED = {"console.hex16", "arith.u16-wrap", "capsule.eid-v1"}


def catalog():
    db = json.loads((ROOT / "knowledge" / "ports.json").read_text())
    assert db["schema"] == 1
    seen = set()
    for row in db["targets"]:
        assert row["id"] not in seen
        seen.add(row["id"])
        assert row["proof"] in {"emulator", "rtl", "surrogate"}
        assert row["units"] in {"octet", "trit", "word48"}
        assert (ROOT / row["recipe"]).is_file(), row
        assert (ROOT / row["evidence"]).is_file(), row
        services = row["services"]
        assert set(services) <= KNOWN and len(set(services)) == len(services)
        if REQUIRED <= set(services):
            assert row["units"] == "octet"
            assert row["portable_goal"] in {"portable-x64", "portable-fe310"}
        if not services:
            assert row["missing"]
    return db["targets"]


def candidates(db, requirements=REQUIRED):
    return [row for row in db if set(requirements) <= set(row["services"])]


def plan(path):
    # Check the envelope here. The native interpreter separately verifies
    # instruction structure and actual effects before granting service access.
    b = path.read_bytes()
    if not (6 < len(b) <= 70 and b[:4] == b"EID\x01"
            and b[4] in (0, 1) and b[5] == len(b) - 6):
        raise ValueError("unrecognized capsule envelope")
    requirements = {"capsule.eid-v1", "arith.u16-wrap"}
    if b[4] & 1:
        requirements.add("console.hex16")
    return {"sha256": sha256(b).hexdigest(), "requires": sorted(requirements),
            "candidates": [{"target": r["id"], "make_goal": r["portable_goal"],
                            "image_in_out": r["portable_image"], "evidence": r["evidence"]}
                           for r in candidates(catalog(), requirements)]}


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--eligible", action="store_true")
    p.add_argument("--plan", type=Path)
    a = p.parse_args()
    if a.plan:
        print(json.dumps(plan(a.plan), indent=2))
        raise SystemExit(0)
    rows = catalog()
    for row in candidates(rows) if a.eligible else rows:
        print(f"{row['id']:15} {row['proof']:10} {row['boot']}; "
              + ("portable capsule verified" if REQUIRED <= set(row["services"]) else row["missing"]))
