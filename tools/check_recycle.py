#!/usr/bin/env python3
"""Prove boot-aware archive reuse on full disposable NVMe catalogs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import struct
import tempfile
from check_boot import firmware
from check_bootfs import (BOOT, BLOCK, BLOCKS, END, PATH, PIN_SPAN, PIN_STRIDE, capsule,
                          fill_catalog, identity, outcome, provision, sha, state, write_slot)
from check_generations import launch
from check_trial import config, journal, require
from inspect_efs import evaluate, export
from mkefs import build_image


def exercise(args, code, variables, root, name, logical):
    root = root/name
    root.mkdir()
    boot, fs = root/"boot.raw", root/"fs.raw"
    old, new = [(args.build_dir/f"bootfs-{k}/BOOTX64.EFI").read_bytes() for k in ("old", "new")]
    pkg = capsule(0x3611)
    raw = bytearray(build_image(BLOCKS,{PATH:pkg,"/system/proof":b"stage-stability"},recycle_pins=True))
    old_digest = provision(raw)
    fill_catalog(raw)
    start = BLOCKS-1-PIN_SPAN
    orphan = start+PIN_STRIDE
    digest = bytes(raw[orphan*BLOCK+48:orphan*BLOCK+80])
    fs.write_bytes(raw)
    old_state = state(1,1,old_digest,pkg)
    candidate_state = state(2,2,digest,pkg)
    if name == "bad-historical-binding":
        recorded_state = state(2,2,bytes([1])*32,pkg)
    else:
        recorded_state = candidate_state
    old_id, candidate = identity(old,1,old_state), identity(new,2,recorded_state)
    disk = bytearray(2048*BOOT)
    tag = b"EIDOLON_M36_BOOTFS"
    disk[:len(tag)] = tag
    write_slot(disk,0,old,old_state)
    write_slot(disk,1,new,candidate_state)
    historical = name in ("historical", "degraded", "bad-historical-binding", "invalid-history")
    lba, head = journal(4 if historical else 1,1 if historical else 0,0,old_id)
    disk[lba*BOOT:(lba+1)*BOOT] = head
    if historical:
        lba, prior = journal(3,1,0 if name=="invalid-history" else 2,old_id,candidate)
        if name == "degraded":
            prior = prior[:-1]+bytes([prior[-1]^1])
        disk[lba*BOOT:(lba+1)*BOOT] = prior
    lba, cfg = config(0,(len(old),len(new)))
    cfg = bytearray(cfg)
    cfg[16:19] = bytes((1,int(name=="reuse-watchdog"),0))
    cfg[32:64] = sha(new)
    target, requested = (1,old_digest) if name=="confirmed" else (2,digest)
    cfg[64:112] = struct.pack("<8sQ32s",b"RETIRE37",target,requested)
    disk[lba*BOOT:(lba+1)*BOOT] = cfg
    boot.write_bytes(disk)

    def run(suffix):
        return launch(args,code,variables,root/suffix,boot,"Haswell",name+suffix,
                      selector="bootfs-selector",terminal=END,transport="nvme",
                      prefix="bootfs",filesystem=fs,fs_logical=logical)

    baseline = (1,1,4,0,"3611")
    initial = run("retire")
    outcome(initial,[baseline],name)
    reasons = {"confirmed":b"protected", "historical":b"protected", "degraded":b"journal",
               "bad-historical-binding":b"binding", "invalid-history":b"journal"}
    if name in reasons:
        require(b"EIDOLON_BOOTFS_RETIRE_REFUSE "+reasons[name] in initial, "expected refusal: "+name)
        require(fs.read_bytes()==raw and boot.read_bytes()==disk, "refusal changed a disk")
        print(f"{name}: refused retirement; both disks unchanged PASS",flush=True)
        return
    require(b"EIDOLON_BOOTFS_RETIRED generation=0002" in initial, "orphan not retired")
    retired = fs.read_bytes()
    at = orphan*BLOCK
    require(retired[at:at+8]==b"EFSFREE2" and retired[at:at+BLOCK]==retired[at+BLOCK:at+2*BLOCK],
            "not mirrored")
    require(retired[:at]==raw[:at] and retired[at+2*BLOCK:]==raw[at+2*BLOCK:], "retirement altered live/archive data")
    with fs.open("rb") as f:
        report = evaluate(f)
    require(report["pins"][1]["retired_generation"]==2 and not report["pin_quarantine"], "inspector missed retirement")
    cold = run("cold-after-retire")
    outcome(cold,[baseline],name+" cold")
    require(fs.read_bytes()==retired and boot.read_bytes()==disk, "retry was not write-free")
    cfg[18]=1
    cfg[64:112]=bytes(48)  # Explicitly switch from maintenance to the existing upgrade request.
    disk[lba*BOOT:(lba+1)*BOOT]=cfg
    boot.write_bytes(disk)
    trial = (2,5,7,1,"3662")
    settled = (1,1,7,0,"3611") if name=="reuse-watchdog" else (2,5,7,0,"3662")
    upgraded = run("reuse")
    outcome(upgraded,[baseline,trial,settled],name+" reused")
    if name=="reuse-watchdog":
        require(b"injected-pre-health" in upgraded and b"EIDOLON_WATCHDOG_ARMED" in upgraded,
                "rollback not driven by watchdog")
    after, selected = fs.read_bytes(), boot.read_bytes()
    require(after[start*BLOCK:at]==raw[start*BLOCK:at] and
            after[(orphan+PIN_STRIDE)*BLOCK:-BLOCK]==raw[(orphan+PIN_STRIDE)*BLOCK:-BLOCK],
            "other archive slots changed")
    outcome(run("cold-after-reuse"),[settled],name+" cold after reuse")
    require(fs.read_bytes()==after and boot.read_bytes()==selected, "cold validation wrote to disk")
    with fs.open("rb") as f:
        report = evaluate(f)
        require([p["generation"] for p in report["pins"]]==[1,5,3,4] and not report["pin_quarantine"],
                "slot reuse did not yield the expected retained generations")
        for slot, wanted in ((0,pkg),(1,capsule(0x3662))):
            result = root/f"archive-{slot}.eidb"
            export(f,report["pins"][slot]["files"][PATH],result)
            require(result.read_bytes()==wanted,"archived file changed")
    print(f"{name}: reclaimed a full slot, authorized OS/FS pair, cold reopened PASS",flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--timeout",type=float,default=50)
    args = p.parse_args()
    code, variables = firmware()
    cases = [("reuse-promote",4096),("reuse-watchdog",512),("confirmed",4096),("historical",4096),
             ("degraded",4096),("bad-historical-binding",4096),("invalid-history",4096)]
    with tempfile.TemporaryDirectory(prefix="eidolon-m37-") as d, ThreadPoolExecutor(max_workers=3) as pool:
        for job in [pool.submit(exercise,args,code,variables,Path(d),*case) for case in cases]:
            job.result()


if __name__=="__main__":
    main()
