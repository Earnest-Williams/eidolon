#!/usr/bin/env python3
"""Independently inspect and export from a regular EidolonFS v1 or v2 image."""
import argparse
import hashlib
import json
import os
import re
import stat
import struct
import uuid

from mkefs import BLOCK, CRASH_BLOCKS, PIN_COUNT, PIN_SPAN, PIN_STRIDE, crc, key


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
LINEAGE_AT, LINEAGE_SINCE_AT = 384, 400
PUBLISHED_AT, CREATED_AT, MODIFIED_AT, TIMED_ROW = 376, 124, 132, 140


def inspect_tree(read, record, v, generation, base, first, end_data, hashes=None,
                 namespace_mode=None, timestamps=None, has_lineage=None, has_history=None):
    def page(i, kind):
        raw = record(i, kind)
        if hashes is not None:
            hashes.append(raw)
        return raw
    b = page(base, f"EFSROOT{v}".encode())
    g, leaves, names, run_count, word = unpack("QIIII", b, 8)
    # Low byte: namespace mode. ROOT_TIMES: per-object and publication times.
    marker, timed = word & 0xff, bool(word & ROOT_TIMES) and v == 2
    identity = marker in (1, 2) and v == 2
    random_ids = marker == 2 and v == 2
    root_oid = b[360:376] if random_ids else b""
    next_object = unpack("Q", b, 352)[0] if identity else 0
    identity_tail = (376 if random_ids else 360) if identity else 352
    published = unpack("Q", b, PUBLISHED_AT)[0] if timed else 0
    lineage = bool(word & ROOT_LINEAGE) and v == 2
    token = b[LINEAGE_AT:LINEAGE_SINCE_AT] if lineage else b""
    since = unpack("Q", b, LINEAGE_SINCE_AT)[0] if lineage else 0
    tail = identity_tail
    zero_tail = not any(b[32 + leaves*80:352])
    if timed:
        zero_tail = zero_tail and not any(b[tail:PUBLISHED_AT])
        tail = PUBLISHED_AT + 8
    if lineage:
        zero_tail = zero_tail and not any(b[tail:LINEAGE_AT])
        tail = LINEAGE_SINCE_AT + 8
    history = bool(word & ROOT_HISTORY) and v == 2
    if history:
        predecessor, actor = unpack("QI", b, 408)
        raw_name = b[420:445]
        profile = raw_name.split(b"\0", 1)[0]
        need(random_ids and not any(b[tail:408]) and generation >= 2 and predecessor == generation - 1 and
             actor in (1, 2, 3) and
             (re.fullmatch(rb"[a-z0-9](?:[a-z0-9-]{0,22}[a-z0-9])?", profile) is not None
              and not any(raw_name[len(profile):]) and len(profile) < len(raw_name) if actor == 2
              else not any(raw_name)), f"invalid publication record at block {base}")
        tail = 445
    zero_tail = zero_tail and not any(b[tail:4092])
    need(g == generation and 0 <= names <= 84 and leaves == (names + 20) // 21 and
         not word & ~(ROOT_TIMES | ROOT_LINEAGE | ROOT_HISTORY | 0xff) and
         marker in ((0, 1, 2) if v == 2 else (0,)) and
         (v == 2 or not word & (ROOT_TIMES | ROOT_LINEAGE | ROOT_HISTORY)) and
         (namespace_mode is None or namespace_mode == marker) and
         (timestamps is None or timestamps == timed) and
         (has_lineage is None or has_lineage == lineage) and
         (has_history is None or has_history == history) and
         (not lineage or (any(token) and 0 < since <= generation)) and
         (not identity or next_object >= 2) and (not random_ids or any(root_oid)) and
         run_count <= (0 if v == 1 else 2048) and zero_tail,
         f"invalid index at block {base}")
    oids = {root_oid}
    shared = []
    for i in range(0, run_count, 253):
        block_number = base + 5 + i // 253
        ext = page(block_number, b"EFSEXT02")
        cnt = min(253, run_count-i)
        need(unpack("QIIQ", ext, 8) == (g, i//253, cnt, 0) and not any(ext[32+cnt*16:4092]),
             f"invalid extent page at block {block_number}")
        shared.extend(unpack("IIQ", ext, 32 + j*16) for j in range(cnt))
    items, objects, allocated, cursor = {}, {}, [], 0
    last = ""
    for i in range(leaves):
        dest = base + i + 1
        partial = page(dest, f"EFSLEAF{v}".encode())
        cnt = min(21, names - 21*i)
        need(unpack("QIIQ", partial, 8) == (g, i, cnt, 0) and not any(partial[32+cnt*192:4092]) and
             b[32+i*80:104+i*80] == partial[32:104] and unpack("Q", b, 104+i*80)[0] == dest,
             f"invalid leaf/index linkage at block {dest}")
        for j in range(cnt):
            row = partial[32+192*j:32+192*(j+1)]
            raw, size, kind, n = unpack("72sQII", row)
            name = path_bytes(raw)
            need(name != "/" and name > last and not any(raw[len(name):]),
                 f"invalid entry {name!r} in block {dest}")
            last = name
            parent = name.rsplit("/", 1)[0]
            need(not parent or items.get(parent, {}).get("kind") == "directory",
                 f"missing directory parent for {name}")
            identity_used = (124 if random_ids else 108) if identity else 92
            need(v == 1 or (not any(row[identity_used:CREATED_AT if timed else 192]) and
                             (not timed or not any(row[TIMED_ROW:]))),
                 f"nonzero reserved bytes for {name}")
            if identity:
                obj, parent_id = unpack("QQ", row, 92)
                expected = items[parent]["object_locator"] if parent else 1
                need(2 <= obj < next_object and parent_id == expected,
                     f"invalid object or parent for {name}")
                if obj in objects:
                    first_row = objects[obj]
                    need(first_row["kind"] == "file" and first_row["parent_locator"] == parent_id and
                         not any(row[72:92]) and (not random_ids or not any(row[108:124])) and
                         (not timed or not any(row[CREATED_AT:TIMED_ROW])), f"invalid alias for {name}")
                    items[name] = dict(first_row)
                    continue
            need(size <= 0xffffffff*BLOCK and (kind == 1 or (kind == 2 and not n and not size)),
                 f"invalid metadata for {name}")
            if v == 2:
                start = unpack("I", row, 88)[0]
                need(start == cursor and n <= run_count-cursor,
                     f"invalid shared extent range for {name}")
                runs = shared[cursor:cursor+n]
                cursor += n
            else:
                need(n <= 6 and not any(row[88+n*16:]), f"invalid inline extents for {name}")
                runs = [unpack("IIQ", row, 88+16*k) for k in range(n)]
            hole, end, eof = [], 0, (size + BLOCK - 1)//BLOCK
            for start, length, addr in runs:
                need(length and end <= start and start+length <= eof and
                     first <= addr < end_data and addr+length <= end_data,
                     f"invalid logical or physical range for {name}")
                if start > end:
                    hole.append([end, start-end])
                end = start + length
                allocated.append((addr, addr+length))
                if end == eof and size % BLOCK:
                    need(not any(read(addr+length-1)[size % BLOCK:]), f"nonzero EOF tail for {name}")
            if end < eof:
                hole.append([end, eof-end])
            items[name] = {"size": size, "kind": "file" if kind == 1 else "directory",
                           "extent_count": n, "extents": runs, "sparse_blocks": hole}
            if timed:
                # UTC nanoseconds since 1970; 0 means the writer had no time.
                created, modified = unpack("QQ", row, CREATED_AT)
                items[name].update(created_ns=created, modified_ns=modified)
            if identity:
                items[name].update(object_locator=obj, parent_locator=parent_id)
                if random_ids:
                    oid = row[108:124]
                    need(any(oid) and oid not in oids, f"zero or duplicate object ID for {name}")
                    oids.add(oid)
                    parent_oid = items[parent]["object_id"] if parent else root_oid.hex()
                    items[name].update(object_id=oid.hex(), parent_id=parent_oid)
                objects[obj] = items[name]
    need(cursor == run_count, "unowned extent records")
    allocated.sort()
    need(all(a[1] <= b[0] for a, b in zip(allocated, allocated[1:])), "overlapping physical extents")
    report = dict(valid=True, files=items, allocated=allocated, timestamps=timed)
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
                magic not in (b"EIDFS001", b"EIDFS002") or
                unpack("I", raw_sb, 8)[0] != int(chr(magic[-1]))):
            report["unsupported"] = True
            raise Invalid(f"unsupported superblock format at block {sb_i}")
        need(magic in (b"EIDFS001", b"EIDFS002"), f"no supported superblock marker at block {sb_i}")
        v = 1 if magic == b"EIDFS001" else 2
        b = record(sb_i, magic)
        version, block_size, count, generation, base = unpack("IIQQQ", b, 8)
        report.update(generation=generation, format=v)
        bank = 5 if v == 1 else 14
        first = 1 + 2 * bank
        need(version == v and block_size == BLOCK and count == blocks and blocks > first + 1 and
             generation and base == 1 + bank * slot, "invalid superblock geometry")
        if v == 2:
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
        else:
            need(not any(b[40:4092]), "reserved superblock bytes are nonzero")
        end_data = (blocks-1-(PIN_SPAN if report.get("pins_feature") else 0)
                    -(CRASH_BLOCKS if report.get("crash_feature") else 0))
        need(end_data > first+1, "pin or crash reservation leaves insufficient data space")
        report.update(inspect_tree(read, record, v, generation, base, first, end_data,
                                   namespace_mode=(2 if inc & 8 else int(bool(inc & 4))) if v == 2 else 0,
                                   timestamps=bool(inc & 16) if v == 2 else False,
                                   has_lineage=bool(inc & 64) if v == 2 else False,
                                   has_history=bool(inc & 128) if v == 2 else False))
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
                retired = recycle and raw[:8] == b"EFSFREE2"
                desc = record(at+j, b"EFSFREE2" if retired else b"EFSPIN01")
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
                tree = inspect_tree(read, record, 2, generation, at+2, 29, end_data, receipts)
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
    need(stat.S_ISREG(st.st_mode) and not st.st_size % BLOCK and st.st_size >= 13*BLOCK,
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
