#!/usr/bin/env python3
"""Compile reviewed recipe data against the port evidence catalog."""
import json
import re
import sys
from pathlib import Path

recipes, catalog, target = map(Path, sys.argv[1:4])
port = sys.argv[4]
doc = json.loads(recipes.read_text())
ports = {p["id"]: p for p in json.loads(catalog.read_text())["targets"]}
if doc["schema"] != 1 or not 1 <= len(doc["recipes"]) <= 32:
    raise ValueError("unsupported schema or recipe count")
items = []
seen = set()
for row in doc["recipes"]:
    if row["port"] != port:
        continue
    name, revision, priority = row["id"], row["revision"], row["priority"]
    fact, branch, group, value = (row[k] for k in ("fact", "branch", "set", "value"))
    binding = (name, revision, fact, branch)
    if (not re.fullmatch(r"[a-z][a-z0-9-]{0,23}", name)
        or not 1 <= revision <= 255 or not 1 <= priority <= 255 or binding in seen
        or row["port"] not in ("q35-x64", "fe310") or not row["proof"]
        or not set(row.get("services", ())) <= set(ports[row["port"]]["services"])):
        raise ValueError(f"invalid or unproven recipe: {row}")
    seen.add(binding)
    f = {"avx2":"FACT_AVX2", "capsule":"FACT_CAPSULE", "m":"FACT_M"}[fact]
    b = {"verified":"VERIFIED", "absent":"ABSENT", "failed":"FAILED", "unknown":"UNKNOWN"}[branch]
    g, v = {
        ("cpu","avx2"): ("GROUP_CPU", "PROFILE_NATIVE"),
        ("cpu","m"): ("GROUP_CPU", "PROFILE_NATIVE"),
        ("cpu","scalar"): ("GROUP_CPU", "PROFILE_SCALAR"),
        ("cpu","software"): ("GROUP_CPU", "PROFILE_SCALAR"),
        ("portable","on"): ("GROUP_PORTABLE", "1")
    }[(group, value)]
    if (fact == "capsule") != (group == "portable"):
        raise ValueError("proof contract does not match target service")
    dependency = row.get("depends_binding", False)
    if not isinstance(dependency, bool):
        raise ValueError("depends_binding must be a boolean")
    items.append((priority, binding, f'    {{"{name}", {revision}, {f}, {b}, {g}, {v}, {int(dependency)}}},'))
if not items:
    raise ValueError(f"missing recipes for {port}")
items.sort(key=lambda r: (-r[0], r[1]))
target.write_text("/* Generated from knowledge/boot-recipes.json and ports.json. */\n"
                  + "\n".join(i[2] for i in items) + "\n")
