#!/usr/bin/env python3
"""Independently inspect and export from a regular EidolonFS v3 image."""
import argparse
import hashlib
import json
import os
import re
import stat
import struct
import uuid

from mkefs import (BLOCK, CRASH_BLOCKS, FIRST, INDEX_MAX, LEAF_MAGIC, MAX_ENTRIES, MAX_EXTENTS, PATH,
                   PER_INDEX, PER_LEAF, PIN_COUNT, PIN_SPAN, PIN_STRIDE, RECORD, crc, key)


class Invalid(Exception):
    pass


def need(ok, reason):
    if not ok:
        raise Invalid(reason)


def unpack(layout, data, at=0):
    return struct.unpack_from("<" + layout, data, at)


def path_bytes(raw):
    name = raw.rstrip(b"\0").decode("ascii")
    return key(name).decode("ascii")


def reader(f, blocks):
    def read(i):
        need(0 <= i < blocks, f"block {i} outside volume")
        f.seek(i * BLOCK)
        b = f.read(BLOCK)
        need(len(b) == BLOCK, f"short read at block {i}")
        return b

    def record(i, magic):
        b = read(i)
        need(b[:8] == magic, f"unexpected marker at block {i}")
        need(unpack("I", b, 4092)[0] == crc(b[:4092]), f"checksum mismatch at block {i}")
        return b

    return read, record


ROOT_TIMES, ROOT_LINEAGE, ROOT_HISTORY = 0x100, 0x200, 0x400
R_NEXT, R_ROOT_OID, R_PUBLISHED, R_LINEAGE, R_LINEAGE_SINCE = 32, 40, 56, 64, 80
R_HISTORY, R_ACTOR, R_NAME, R_NAME_END, R_COUNTS, R_PTRS = 88, 96, 100, 125, 128, 144


def inspect_tree(read, record, generation, base, first, end_data, hashes=None,
                 namespace_mode=None, timestamps=None, has_lineage=None, has_history=None):
    """Decode and check one root and its three trees: bindings by path,
    objects by locator, runs by object and page."""
    def page(i, kind):
        raw = record(i, kind)
        if hashes is not None:
            hashes.append(raw)
        return raw
    b = page(base, b"EFSROOT3")
    g, names, objects_count, run_count, word = unpack("QIIII", b, 8)
    marker = word & 0xff
    timed, lineage, history = bool(word & ROOT_TIMES), bool(word & ROOT_LINEAGE), bool(word & ROOT_HISTORY)
    identity, random_ids = marker in (1, 2), marker == 2
    next_object, = unpack("Q", b, R_NEXT)
    root_oid = b[R_ROOT_OID:R_ROOT_OID + 16]
    published, = unpack("Q", b, R_PUBLISHED)
    token = b[R_LINEAGE:R_LINEAGE + 16]
    since, = unpack("Q", b, R_LINEAGE_SINCE)
    predecessor, actor = unpack("QI", b, R_HISTORY)
    raw_name = b[R_NAME:R_NAME_END]
    profile = raw_name.split(b"\0", 1)[0]
    counts = unpack("III", b, R_COUNTS)
    pointers = sum(counts)
    need(g == generation and not word & ~(ROOT_TIMES | ROOT_LINEAGE | ROOT_HISTORY | 0xff) and
         marker in (0, 1, 2) and
         (namespace_mode is None or namespace_mode == marker) and
         (timestamps is None or timestamps == timed) and
         (has_lineage is None or has_lineage == lineage) and
         (has_history is None or has_history == history) and
         next_object >= 2 and names <= MAX_ENTRIES and objects_count <= names and run_count <= MAX_EXTENTS and
         (any(root_oid) if random_ids else not any(root_oid)) and
         (timed or not published) and
         ((any(token) and 0 < since <= generation) if lineage else not any(b[R_LINEAGE:R_HISTORY])) and
         ((random_ids and 0 < predecessor < generation and actor in (1, 2, 3) and
           (re.fullmatch(rb"[a-z0-9](?:[a-z0-9-]{0,22}[a-z0-9])?", profile) is not None
            and not any(raw_name[len(profile):]) and len(profile) < len(raw_name) if actor == 2
            else not any(raw_name))) if history else not any(b[R_HISTORY:R_NAME_END])) and
         not any(b[R_NAME_END:R_COUNTS]) and not any(b[R_COUNTS + 12:R_PTRS]) and
         all(c <= INDEX_MAX for c in counts) and not any(b[R_PTRS + 16 * pointers:4092]),
         f"invalid root header at block {base}")
    claimed = set()

    def claim(start, count, what):
        need(first <= start and start + count <= end_data, f"{what} outside the data area")
        span = set(range(start, start + count))
        need(not span & claimed, f"{what} shares blocks")
        claimed.update(span)

    def child(ptr, magic, tree, leaf):
        at, check, count = ptr
        claim(at, 1, f"metadata block {at}")
        raw = page(at, magic)
        written, header_count, header_tree = unpack("QII", raw, 8)
        need(unpack("I", raw, 4092)[0] == check and 0 < written <= g and header_tree == tree and
             (not leaf or header_count == count) and not any(raw[24:32]),
             f"invalid {'leaf' if leaf else 'index'} block {at}")
        return raw, header_count

    records, metadata = ([], [], []), []
    expect = (names, objects_count, run_count)
    for tree, at in zip(range(3), (0, counts[0], counts[0] + counts[1])):
        need(bool(counts[tree]) == bool(expect[tree]), f"tree {tree} index count disagrees")
        for i in range(counts[tree]):
            ptr = unpack("QII", b, R_PTRS + 16 * (at + i))
            raw, kids = child(ptr, b"EFSINDX3", tree, False)
            metadata.append(ptr[0])
            need(0 < kids <= PER_INDEX and not any(raw[32 + 16 * kids:4092]), f"invalid index block {ptr[0]}")
            total = 0
            for k in range(kids):
                lp = unpack("QII", raw, 32 + 16 * k)
                need(0 < lp[2] <= PER_LEAF[tree], f"invalid leaf pointer in block {ptr[0]}")
                leaf, _ = child(lp, LEAF_MAGIC[tree], tree, True)
                metadata.append(lp[0])
                size = RECORD[tree]
                need(not any(leaf[32 + size * lp[2]:4092]), f"nonzero leaf tail at block {lp[0]}")
                records[tree].extend(leaf[32 + size * j:32 + size * (j + 1)] for j in range(lp[2]))
                total += lp[2]
            need(total == ptr[2], f"index block {ptr[0]} covers the wrong record count")
        need(len(records[tree]) == expect[tree], f"tree {tree} holds the wrong record count")
    objects, last = {}, 0
    oids = {root_oid} if random_ids else set()
    for row in records[1]:
        obj, oid, size, kind, n, created, modified = unpack("Q16sQIIQQ", row)
        need(last < obj < next_object and obj >= 2 and kind in (1, 2) and size <= 0xffffffff * BLOCK and
             (kind == 1 or (not size and not n)) and not any(row[56:]) and
             (timed or not (created or modified)) and
             ((any(oid) and oid not in oids) if random_ids else not any(oid)),
             f"invalid object record {obj}")
        oids.add(oid)
        last = obj
        objects[obj] = dict(size=size, kind=kind, n=n, oid=oid, created=created, modified=modified, runs=[])
    owners = iter(sorted(objects))
    current = None
    for row in records[2]:
        obj, logical, length, physical = unpack("QIIQ", row)
        while current is None or (obj != current and len(objects[current]["runs"]) == objects[current]["n"]):
            current = next(owners, None)
            need(current is not None, "runs without an owner")
        entry = objects[current]
        need(obj == current and len(entry["runs"]) < entry["n"] and length, f"invalid run for object {obj}")
        end = entry["runs"][-1][0] + entry["runs"][-1][1] if entry["runs"] else 0
        need(end <= logical and logical + length <= (entry["size"] + BLOCK - 1) // BLOCK,
             f"invalid logical range for object {obj}")
        claim(physical, length, f"extent of object {obj}")
        entry["runs"].append((logical, length, physical))
    need(all(len(o["runs"]) == o["n"] for o in objects.values()), "objects missing runs")
    items, bound, last_name = {}, {}, ""
    for row in records[0]:
        raw = row[:PATH]
        obj, parent_id = unpack("QQ", row, PATH)
        name = path_bytes(raw)
        need(name != "/" and name > last_name and not any(raw[len(name):]), f"invalid entry {name!r}")
        last_name = name
        parent = name.rsplit("/", 1)[0]
        need(not parent or items.get(parent, {}).get("kind") == "directory",
             f"missing directory parent for {name}")
        expected = items[parent]["object_locator_"] if parent else 1
        need(obj in objects and parent_id == expected, f"invalid object or parent for {name}")
        o = objects[obj]
        if obj in bound:
            need(o["kind"] == 1 and bound[obj] == parent_id, f"invalid alias for {name}")
        bound[obj] = parent_id
        hole, end, eof = [], 0, (o["size"] + BLOCK - 1) // BLOCK
        for start, length, _ in o["runs"]:
            if start > end:
                hole.append([end, start - end])
            end = start + length
        if end < eof:
            hole.append([end, eof - end])
        entry = {"size": o["size"], "kind": "file" if o["kind"] == 1 else "directory",
                 "extent_count": o["n"], "extents": list(o["runs"]), "sparse_blocks": hole,
                 "object_locator_": obj}
        if timed:
            # UTC nanoseconds since 1970; 0 means the writer had no time.
            entry.update(created_ns=o["created"], modified_ns=o["modified"])
        if identity:
            entry.update(object_locator=obj, parent_locator=parent_id)
            if random_ids:
                parent_oid = items[parent]["object_id"] if parent else root_oid.hex()
                entry.update(object_id=o["oid"].hex(), parent_id=parent_oid)
        items[name] = entry
    need(set(bound) == set(objects), "unnamed objects")
    allocated = []
    for obj, o in objects.items():
        for start, length, physical in o["runs"]:
            allocated.append((physical, physical + length))
            if start + length == (o["size"] + BLOCK - 1) // BLOCK and o["size"] % BLOCK:
                need(not any(read(physical + length - 1)[o["size"] % BLOCK:]), f"nonzero EOF tail for object {obj}")
    for entry in items.values():
        del entry["object_locator_"]
    allocated.sort()
    report = dict(valid=True, files=items, allocated=allocated, metadata=sorted(metadata), timestamps=timed)
    if timed:
        report["published_ns"] = published
    if lineage:
        report.update(lineage=token.hex(), lineage_since=since)
    if history:
        report["publication"] = dict(previous=predecessor, actor=actor, name=profile.decode("ascii"))
    if identity:
        report.update(namespace=True, namespace_mode=marker, next_object_locator=next_object)
        if random_ids:
            report["root_object_id"] = root_oid.hex()
    return report


def inspect_bank(f, blocks, slot):
    sb_i = blocks - 1 if slot else 0
    report = {"superblock": sb_i, "valid": False}
    read, record = reader(f, blocks)
    try:
        raw_sb = read(sb_i)
        magic = raw_sb[:8]
        if magic.startswith(b"EIDFS") and unpack("I", raw_sb, 4092)[0] == crc(raw_sb[:4092]) and (
                magic != b"EIDFS003" or unpack("I", raw_sb, 8)[0] != 3):
            report["unsupported"] = True
            raise Invalid(f"unsupported superblock format at block {sb_i}")
        need(magic == b"EIDFS003", f"no supported superblock marker at block {sb_i}")
        b = record(sb_i, magic)
        version, block_size, count, generation, base = unpack("IIQQQ", b, 8)
        report.update(generation=generation, format=3)
        need(version == 3 and block_size == BLOCK and count == blocks and blocks > FIRST + 1 and
             blocks <= 1 << 22 and generation and base == 1 + slot, "invalid superblock geometry")
        comp, ro, inc, idb = unpack("QQQ16s", b, 40)
        need(any(idb) and not any(b[80:4092]), "invalid UUID or reserved bytes")
        report.update(uuid=str(uuid.UUID(bytes=idb)), compatible=comp, read_only=bool(ro))
        report["pins_feature"] = bool(inc & 1)
        report["recycle_pins"] = bool(inc & 2)
        report["timestamps_feature"] = bool(inc & 16)
        report["crash_feature"] = bool(inc & 32)
        if inc & ~240 not in (0, 1, 3, 4, 5, 7, 12, 13, 15) or (inc & 128 and inc & 15 != 15):
            report["unsupported"] = True
            raise Invalid(f"unsupported incompatible feature mask 0x{inc:x}")
        end_data = (blocks-1-(PIN_SPAN if report.get("pins_feature") else 0)
                    -(CRASH_BLOCKS if report.get("crash_feature") else 0))
        need(end_data > FIRST+1, "pin or crash reservation leaves insufficient data space")
        report.update(inspect_tree(read, record, generation, base, FIRST, end_data,
                                   namespace_mode=2 if inc & 8 else int(bool(inc & 4)),
                                   timestamps=bool(inc & 16), has_lineage=bool(inc & 64),
                                   has_history=bool(inc & 128)))
    except (Invalid, UnicodeError, ValueError) as exc:
        report["reason"] = str(exc)
    return report


def inspect_pins(f, blocks, identity, recycle):
    read, record = reader(f, blocks)
    end_data = blocks-1-PIN_SPAN
    rows = []
    for i in range(PIN_COUNT):
        at = end_data+i*PIN_STRIDE
        row = dict(slot=i, valid=False, uuid=identity, descriptor_blocks=[at, at+1])
        copies = []
        errors = []
        for j in range(2):
            try:
                raw = read(at+j)
                if not any(raw):
                    continue
                retired = recycle and raw[:8] == b"EFSFREE3"
                desc = record(at+j, b"EFSFREE3" if retired else b"EFSPIN03")
                slot, managed, generation, base, ident, digest = unpack("IIQQ16s32s", desc, 8)
                need((slot, base, ident) == (i, at+2, uuid.UUID(identity).bytes)
                     and (managed == 0 or (managed == 1 and recycle)) and generation and any(digest) and not any(desc[80:4092]),
                     f"invalid pin descriptor at block {at+j}")
                copies.append((j, retired, generation, digest, managed))
            except (Invalid, OSError) as exc:
                errors.append(str(exc))
        row.update(valid_descriptors=len(copies), descriptor_errors=errors)
        try:
            if not copies and not errors:
                row["blank"] = True
            else:
                need(copies, "no trustworthy descriptor")
                chosen = copies[0]
                if len(copies) == 2:
                    a, b = copies
                    if a[2:] == b[2:]:
                        chosen = b if b[1] else a
                    else:
                        need(not a[1] and b[1] and a[2] > b[2],
                             "pin mirrors disagree")
                _, retired, generation, digest, managed = chosen
                if managed:
                    row["history_managed"] = True
                if retired:
                    row.update(retired_generation=generation, retired_digest=digest.hex())
                    rows.append(row)
                    continue
                row.update(generation=generation, digest=digest.hex())
                receipts = []
                tree = inspect_tree(read, record, generation, at+2, FIRST, end_data, receipts)
                check = bytes(32)
                for page in receipts:
                    check = hashlib.sha256(check+page).digest()
                need(check == digest, "archived tree digest mismatch")
                row.update(tree)
        except (Invalid, OSError, UnicodeError, ValueError) as exc:
            row["reason"] = str(exc)
        rows.append(row)
    return rows


def namespace_sequence(old, new):
    """Check format direction and the identity of retained objects."""
    prev, cur = old.get("namespace_mode", 0), new.get("namespace_mode", 0)
    if cur < prev or new.get("next_object_locator", 0) < old.get("next_object_locator", 0):
        return False
    if prev != 2:
        return True
    if new["root_object_id"] != old["root_object_id"]:
        return False
    ids = {entry["object_locator"]: (entry["object_id"], entry["kind"])
           for entry in old["files"].values()}
    retained = {oid for oid, _ in ids.values()}
    for entry in new["files"].values():
        locator, oid = entry["object_locator"], entry["object_id"]
        if locator in ids:
            if ids[locator] != (oid, entry["kind"]):
                return False
        elif locator < old["next_object_locator"] or oid in retained:
            return False
    return True

def namespace_agrees(a, b):
    if a["generation"] == b["generation"]:
        return all(a.get(key) == b.get(key) for key in
                   ("namespace_mode", "root_object_id", "next_object_locator", "files",
                    "lineage", "lineage_since", "published_ns", "publication"))
    if all(tree.get("namespace_mode") != 2 for tree in (a, b)):
        return True
    old, new = sorted((a, b), key=lambda tree: tree["generation"])
    return namespace_sequence(old, new)


def quarantine_pins(pins, banks):
    newest = banks[-1]
    for pin in pins:
        if not pin["valid"]:
            continue
        if ((pin["generation"] > newest["generation"] and
             (pin.get("namespace_mode") == 2 or newest.get("namespace_mode") == 2)) or
                not all(namespace_agrees(pin, bank) for bank in banks)):
            pin.update(valid=False, reason="archive disagrees with published generation history")
    live = [pin for pin in pins if pin["valid"]]
    conflicting = {p["slot"] for i, a in enumerate(live) for b in live[:i]
                   if not namespace_agrees(a, b) for p in (a, b)}
    for pin in live:
        if pin["slot"] in conflicting:
            pin.update(valid=False, reason="archive disagrees with another retained generation")


def lineage_sequence(old, new):
    if old.get("lineage") == new.get("lineage"):
        return old.get("lineage_since") == new.get("lineage_since")
    return "lineage" in new and new["lineage_since"] == new["generation"]


def evaluate(f, expected=None):
    st = os.fstat(f.fileno())
    need(stat.S_ISREG(st.st_mode) and not st.st_size % BLOCK and st.st_size >= (FIRST + 2)*BLOCK,
         "expected a block-aligned regular image")
    blocks = st.st_size//BLOCK
    banks = [inspect_bank(f, blocks, s) for s in (0, 1)]
    success = sorted((r for r in banks if r["valid"]), key=lambda r: r["generation"])
    chosen, retired, reason = None, 0, "no valid superblock and metadata tree"
    pins=[]
    if success:
        newest = success[-1]
        if any(r.get("unsupported") for r in banks):
            reason = "a recognizable bank requires unsupported features"
        elif len(success) == 2 and (newest.get("uuid") != success[0].get("uuid") or
                                      newest["format"] != success[0]["format"] or
                                      newest.get("pins_feature") != success[0].get("pins_feature") or
                                      newest.get("recycle_pins") != success[0].get("recycle_pins") or
                                      (success[0].get("timestamps") and not newest.get("timestamps")) or
                                      (success[0].get("publication") and not newest.get("publication")) or
                                      (success[0].get("crash_feature") and not newest.get("crash_feature")) or
                                      not lineage_sequence(success[0], newest) or
                                      not namespace_sequence(success[0], newest) or
                                      newest["generation"] != success[0]["generation"]+1):
            reason = "valid banks disagree on identity or generation sequence"
        elif expected and newest.get("uuid") != expected:
            reason = "selected volume does not match requested UUID"
        else:
            chosen = newest["generation"]
            if newest.get("pins_feature"):
                pins=inspect_pins(f,blocks,newest["uuid"],newest.get("recycle_pins",False))
                quarantine_pins(pins, success)
            reason = "newest complete generation" if len(success) == 2 else "only complete generation"
            if len(success) == 2:
                previous = success[0]["allocated"]
                current = newest["allocated"]
                retired = sum(b-a for a,b in previous)-sum(
                    max(0,min(b,d)-max(a,c)) for a,b in previous for c,d in current)
    crash = None
    if chosen is not None and success[-1].get("crash_feature"):
        crash = inspect_crash(f, blocks, bool(success[-1].get("pins_feature")))
    return dict(blocks=blocks, selected=chosen, selection_reason=reason,
                previous_only_blocks=retired, banks=banks, pins=pins, crash_area=crash,
                pin_quarantine=any(("reason" in row) or row.get("generation",0)>chosen or
                                    row.get("retired_generation",0)>=chosen for row in pins))


def inspect_crash(f, blocks, pins):
    """The raw crash area: where it is and whether it holds a dump."""
    base = blocks-1-(PIN_SPAN if pins else 0)-CRASH_BLOCKS
    f.seek(base*BLOCK)
    head = f.read(BLOCK)
    row = dict(base=base, blocks=CRASH_BLOCKS, dump=None)
    if not any(head):
        return row
    magic, boot, size, when, digest = struct.unpack_from("<8sQQQI", head, 0)
    valid = (magic == b"EIDCRSH1" and struct.unpack_from("<I", head, 4092)[0] == crc(head[:4092])
             and size <= (CRASH_BLOCKS-1)*BLOCK)
    dump = dict(valid=valid, boot=f"{boot:016x}", bytes=size, time_ns=when)
    if valid:
        f.seek((base+1)*BLOCK)
        text = f.read(size)
        dump["valid"] = len(text) == size and crc(text) == digest
        dump["text"] = text.decode("ascii", "replace")
    row["dump"] = dump
    return row


def export(f, file, output):
    need(file["kind"] == "file", "can only export a regular file")
    with open(output, "xb") as g:
        for logical, n, physical in file["extents"]:
            g.seek(logical*BLOCK)
            f.seek(physical*BLOCK)
            remaining = min(n*BLOCK, file["size"] - logical*BLOCK)
            while remaining:
                buf = f.read(min(remaining, 1 << 20))
                need(bool(buf), "short read during export")
                g.write(buf)
                remaining -= len(buf)
        g.truncate(file["size"])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("image")
    p.add_argument("--uuid", type=uuid.UUID)
    p.add_argument("--extract")
    p.add_argument("--output")
    p.add_argument("--generation", type=int)
    a = p.parse_args()
    if bool(a.extract) != bool(a.output) or (a.generation is not None and not a.extract):
        p.error("--extract and --output must be paired; --generation is for extraction")
    try:
        fd = os.open(a.image, os.O_RDONLY | os.O_NONBLOCK)
        with os.fdopen(fd, "rb") as f:
            result = evaluate(f, str(a.uuid) if a.uuid else None)
            if a.extract:
                # A valid tree alone is not a validated volume history.
                need(result["selected"] is not None, result["selection_reason"])
                selected = result["selected"] if a.generation is None else a.generation
                gen = next((b for b in (result["banks"] if a.generation is None else result["pins"]+result["banks"])
                            if b["valid"] and b["generation"] == selected
                            and (not a.uuid or b.get("uuid") == str(a.uuid))), None)
                need(gen and a.extract in gen["files"], "requested generation or file is not readable")
                export(f, gen["files"][a.extract], a.output)
            print(json.dumps(result, indent=2, sort_keys=True))
        if not result["selected"] and not a.extract:
            raise SystemExit(1)
    except (Invalid, OSError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
