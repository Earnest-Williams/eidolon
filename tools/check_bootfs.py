#!/usr/bin/env python3
"""Exercise exact boot/FS pairing across real QEMU resets and process cuts."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time

from check_boot import firmware
from check_generations import identity, launch, sha, write_slot
from check_trial import config, journal, require
from inspect_efs import evaluate, export, inspect_tree, need
from mkefs import BLOCK, FIRST, PIN_SPAN, PIN_STRIDE, block, build_image, crc, meta_reserve, metadata_blocks
from doc_limits import Limits, ROOT

COMMIT_METADATA = Limits(ROOT).constant("storage", "EFS_COMMIT_METADATA")

BOOT=512
BLOCKS=160
MAX64=(1<<64)-1
FORMATTED=1_600_000_000*10**9  # 2020-09-13: the timed case's format-time stamp
PATH="/system/boot.eidb"
UUID=bytes(range(16))
END=re.compile(rb"EIDOLON_BOOTFS_(?:STABLE|STOP cut-[a-z-]+)\r?\n")
RUN=re.compile(rb"EIDOLON_BOOTFS_RUNNING os=(\d) pinned=([0-9a-f]{4}) live=([0-9a-f]{4}) trial=(\d)\r?\n"
               rb"([0-9a-f]{4})\r?\nEIDOLON_BOOTFS_EXECUTED")


def capsule(number):
    return b"EID\1\1\5\1"+struct.pack("<H",number)+b"\4\xff"


def chain(pages):
    digest=bytes(32)
    for data in pages:
        digest=sha(digest+data)
    return digest


def state(os_id, version, digest, package):
    return struct.pack("<Q8s16sQ32s32sI",os_id,b"EIDPAIR1",UUID,version,digest,sha(package),
                       len(package)).ljust(BOOT,b"\0")


def tree_digest(fs, base, gen):
    """Walk a root and its trees as the reader does and chain the pages."""
    pages=[]

    def read(i):
        return bytes(fs[i*BLOCK:(i+1)*BLOCK])

    def record(i, magic):
        data=read(i)
        need(data[:8]==magic and struct.unpack_from("<I",data,4092)[0]==crc(data[:4092]),
             f"bad block {i}")
        return data
    inspect_tree(read,record,gen,base,FIRST,BLOCKS-1-PIN_SPAN,pages)
    return chain(pages)


def tree_copy(fs, tree, gen):
    """Copy the formatted root header elsewhere as generation gen. Its trees
    are shared: their blocks were written by an earlier generation."""
    root=bytearray(fs[BLOCK:2*BLOCK])
    require(struct.unpack_from("<III",root,16)==(3,3,2),"unexpected boot-history fixture layout")
    struct.pack_into("<Q",root,8,gen)
    fs[tree*BLOCK:(tree+1)*BLOCK]=block(root[:4092])
    return tree_digest(fs,tree,gen)


def provision(fs, slot=0, gen=1):
    """Independent formatter for an initially pinned revision."""
    a=BLOCKS-1-PIN_SPAN+slot*PIN_STRIDE
    tree=a+2
    digest=tree_copy(fs,tree,gen)
    desc=block(struct.pack("<8sIIQQ16s32s",b"EFSPIN03",slot,0,gen,tree,UUID,digest))
    fs[a*BLOCK:(a+2)*BLOCK]=desc+desc
    return digest


def fill_catalog(fs):
    for slot in range(1,4):
        provision(fs,slot,slot+1)
    for at,base,gen in [(0,1,3),(BLOCKS-1,2,4)]:
        tree_copy(fs,base,gen)
        sb=bytearray(fs[:BLOCK])
        struct.pack_into("<QQ",sb,24,gen,base)
        fs[at*BLOCK:(at+1)*BLOCK]=block(sb[:4092])


def outcome(log, expect, name):
    actual=[(int(os),int(pin,16),int(live,16),int(trial),contents.decode())
            for os,pin,live,trial,contents in RUN.findall(log)]
    require(actual==expect,f"{name}: {actual} != {expect}\n{log[-2500:]!r}")
    require(log.count(b"EIDOLON_KERNEL_OK post-exit-boot-services")==len(expect) and
            log.count(b"EIDOLON_FS_NVME ns=00000007")==len(expect),
            f"{name}: expected native storage after firmware exit")


def scenario(args, code, variables, root, name, fault, logical):
    boot=root/(name+"-boot.raw")
    fs=root/(name+"-fs.raw")
    old=(args.build_dir/"bootfs-old/BOOTX64.EFI").read_bytes()
    new=(args.build_dir/"bootfs-new/BOOTX64.EFI").read_bytes()
    old_package=capsule(0x3611)
    timed=name=="promote-timed"
    free=next((n for key,n in (("full-data-",0),("one-free-",1),("two-free-",2))
               if name.startswith(key)),None)
    # A full volume: data may not take the metadata reserve, and staging
    # keeps room for the metadata of its two commits, so "free" counts the
    # blocks beyond both.
    data=BLOCKS-1-PIN_SPAN-FIRST
    room=data-metadata_blocks(3,2)-1-meta_reserve(BLOCKS-1-PIN_SPAN)-2*COMMIT_METADATA
    proof=b"stage-stability" if free is None else b"p"*((room-free)*BLOCK)
    generation_limit=name.startswith("generation-limit-")
    journal_limit=name=="journal-sequence-limit"
    attempt_limit=name=="journal-attempt-limit"
    exact_counters=name=="exact-counter-headroom"
    live=MAX64-2 if generation_limit else MAX64-3 if exact_counters else 1
    raw=bytearray(build_image(BLOCKS,{PATH:old_package,"/system/proof":proof},pins=True,
                              times=FORMATTED if timed else None))
    started=time.time_ns()
    pin=provision(raw)
    if generation_limit or exact_counters:
        tree_copy(raw,1,live)
        sb=bytearray(raw[:BLOCK])
        struct.pack_into("<Q",sb,24,live)
        raw[:BLOCK]=block(sb[:4092])
    if name=="full-catalog":
        fill_catalog(raw)
    recovered = name.startswith("recover-")
    quarantined = name.startswith("recover-quarantine-")
    if recovered:
        # Valid published superblock, damaged newest tree; keep the pinned
        # generation and its bytes intact so the baseline still runs.
        tree_copy(raw,2,2)
        sb=bytearray(raw[:BLOCK])
        struct.pack_into("<QQ",sb,24,2,2)
        if quarantined:
            # The lost publication advertised namespace activation; the
            # older readable root is fenced until explicitly accepted.
            struct.pack_into("<Q",sb,56,struct.unpack_from("<Q",sb,56)[0] | 12)
        raw[-BLOCK:]=block(sb[:4092])
        raw[2*BLOCK+200]^=1
    fs.write_bytes(raw)
    initial_state=state(1,1,pin,old_package)
    old_id=identity(old,1,initial_state)
    orig=bytearray(2048*BOOT)
    tag=b"EIDOLON_M36_BOOTFS"
    orig[:len(tag)]=tag
    res,cfg=config(0,(len(old),len(new)))
    cfg=bytearray(cfg)
    cfg[16:19]=bytes((1,fault,1))
    cfg[32:64]=sha(new)
    orig[res*BOOT:(res+1)*BOOT]=cfg
    write_slot(orig,0,old,initial_state)
    write_slot(orig,1,new,bytes(BOOT))
    sequences=(MAX64-3,MAX64-2) if journal_limit else (MAX64-4,MAX64-3) if exact_counters else (1,)
    attempt=MAX64 if attempt_limit else MAX64-1 if exact_counters else 0
    for seq in sequences:
        lba,j=journal(seq,attempt,0,old_id)
        orig[lba*BOOT:(lba+1)*BOOT]=j
    boot.write_bytes(orig)

    def run(suffix,cut=False,cpu="Haswell"):
        return launch(args,code,variables,root/(name+suffix),boot,cpu,name+suffix,
                      selector="bootfs-selector",terminal=END,transport="nvme",
                      prefix="bootfs",power_cut=cut,filesystem=fs,fs_logical=logical)

    reason=(b"staging-data-space" if free in (0,1) else
            b"filesystem-generation-limit" if generation_limit else
            b"journal-readonly-or-counter-limit" if journal_limit or attempt_limit else None)
    if reason:
        for suffix in ("-initial","-cold"):
            refused=run(suffix)
            outcome(refused,[(1,1,live&0xffff,0,"3611")],name+suffix)
            require(b"EIDOLON_BOOTFS_REFUSE "+reason in refused and
                    b"EIDOLON_BOOTFS_PINNED" not in refused and
                    b"EIDOLON_BOOTFS_PENDING" not in refused and
                    boot.read_bytes()==orig and fs.read_bytes()==raw,
                    "preflight used the one-shot attempt or changed either disk")
        print(name+": preflight refusal leaves both disks intact and the trial pending PASS",
              flush=True)
        return

    if exact_counters:
        first=run("-initial")
        good=(2,0xfffd,0xffff,0,"3662")
        outcome(first,[(1,1,0xfffc,0,"3611"),(2,0xfffd,0xffff,1,"3662"),good],name)
        require(b"EIDOLON_TRIAL_PROMOTED" in first,"last usable counters did not promote")
        settled=boot.read_bytes(),fs.read_bytes()
        outcome(run("-cold"),[good],name+" cold")
        require(settled==(boot.read_bytes(),fs.read_bytes()),"exhausted counter cold boot wrote data")
        with fs.open("rb") as stream:
            read=evaluate(stream)
        require(read["selected"]==MAX64 and
                {p["generation"] for p in read["pins"] if p["valid"]}=={1,MAX64-2},
                "filesystem generations wrapped at the boundary")
        print(name+": final filesystem generations, journal records and attempt ID promote PASS",
              flush=True)
        return

    if fault==9:
        stopped=run("-armed",cut=True)
        outcome(stopped,[(1,1,1,0,"3611")],name+" cut")
        require(b"cut-after-arm-before-data" in stopped and fs.read_bytes()==raw and
                boot.read_bytes()[36*BOOT]==1,"attempt was not durable before the first data write")
        boot_after=boot.read_bytes()
        reopened=run("-cold")
        outcome(reopened,[(1,1,1,0,"3611")],name+" cold")
        require(b"EIDOLON_BOOTFS_STABLE" in reopened and b"cut-after-arm" not in reopened and
                b"EIDOLON_BOOTFS_PENDING" not in reopened and boot.read_bytes()==boot_after and
                fs.read_bytes()==raw,"an armed interruption retried staging")
        print(name+": latch survives interruption before first write and forbids retry PASS",
              flush=True)
        return

    if quarantined:
        refused=run("-quarantined")
        outcome(refused,[(1,1,1,0,"3611")],name+" quarantine")
        require(b"EIDOLON_BOOTFS_REFUSE pin-capacity-or-readonly" in refused and
                b"EIDOLON_BOOTFS_PENDING" not in refused and
                boot.read_bytes()==orig and fs.read_bytes()==raw,
                "quarantine consumed the one-shot attempt or modified storage")
        repair=subprocess.run([str((args.build_dir/"host/efs-recover").resolve()),
                               "--accept-surviving",str(fs)],capture_output=True,text=True)
        require(repair.returncode==0 and "lineage:" in repair.stdout,
                f"host could not accept the survivor: {repair.stdout} {repair.stderr}")
        retried=run("-repaired")
        outcome(retried,[(1,1,2,0,"3611"),(2,3,5,1,"3662"),(2,3,5,0,"3662")],
                name+" repaired")
        require(b"EIDOLON_TRIAL_PROMOTED" in retried,"retry did not promote")
        print(name+": refusal preserves attempt; accepted survivor boots and stages the trial PASS",
              flush=True)
        return

    if recovered:
        refused=run("-no-entropy",cpu="Haswell,-rdrand,-rdseed")
        outcome(refused,[(1,1,1,0,"3611")],name+" no entropy")
        require(b"EIDOLON_BOOTFS_REFUSE lineage-entropy" in refused and
                b"EIDOLON_BOOTFS_PENDING" not in refused and
                boot.read_bytes()==orig and fs.read_bytes()==raw,
                "unavailable entropy consumed the one-shot attempt or modified storage")
        retried=run("-with-entropy",cpu="Haswell,+rdrand")
        outcome(retried,[(1,1,1,0,"3611"),(2,2,4,1,"3662"),(2,2,4,0,"3662")],
                name+" with entropy")
        with fs.open("rb") as image:
            report=evaluate(image)
        final=next(b for b in report["banks"] if b["valid"] and b["generation"]==report["selected"])
        require(final.get("lineage_since")==2 and final.get("lineage") not in (None,"0"*32),
                "the trial did not publish a durable recovery lineage")
        print(name+": entropy refusal preserves attempt and storage; next boot publishes lineage and promotes PASS",
              flush=True)
        return

    cut=fault in (2,5,6,8) or name in ("damaged-root","damaged-package")
    initial=run("-initial",cut)
    if name=="full-catalog":
        old_record=(1,1,4,0,"3611")
        outcome(initial,[old_record],name)
        require(b"EIDOLON_BOOTFS_REFUSE pin-capacity-or-readonly" in initial and
                b"EIDOLON_BOOTFS_PENDING" not in initial and fs.read_bytes()==raw,
                "full catalog altered data or authorized an upgrade")
        outcome(run("-cold"),[old_record],name+" cold")
        print(name+": full catalog leaves baseline running without writes to EidolonFS PASS",flush=True)
        return
    base=(1,1,1,0,"3611")
    trial=(2,2,4,1,"3662")
    good=(2,2,4,0,"3662")
    rollback=(1,1,4,0,"3611")
    if cut:
        outcome(initial,[base],name)
        wanted={2:b"cut-after-pin-before-pending",8:b"cut-before-pin-publication"}.get(fault,b"cut-after-pending")
        require(wanted in initial,"cut point not observed")
    else:
        route={0:[base,trial,good],1:[base,trial,rollback]}.get(fault,[base,rollback])
        outcome(initial,route,name)
        if fault==1:
            require(b"EIDOLON_WATCHDOG_ARMED" in initial and b"injected-pre-health" in initial and
                    b"EIDOLON_TRIAL_PROMOTED" not in initial,"watchdog did not roll back candidate")
        if fault in (3,4,7):
            require(b"EIDOLON_BOOTFS_REFUSE storage-binding" in initial and
                    b"EIDOLON_TRIAL_LAUNCH" not in initial,"invalid pair launched")
    after=fs.read_bytes()
    p0=BLOCKS-1-PIN_SPAN
    p1=p0+PIN_STRIDE
    require(after[p0*BLOCK:p1*BLOCK]==raw[p0*BLOCK:p1*BLOCK],"baseline pin was overwritten")
    pinblock=after[p1*BLOCK:(p1+1)*BLOCK]
    if fault==8:
        require(not any(pinblock) and b"EFSROOT3"==after[(p1+2)*BLOCK:(p1+2)*BLOCK+8],
                "prepublication cut did not leave an invisible archive")
    else:
        require(pinblock[:8]==b"EFSPIN03" and pinblock==after[(p1+1)*BLOCK:(p1+2)*BLOCK],
                "candidate archive was not durably mirrored")
        tree=p1+2
        archived=struct.unpack_from("<Q",pinblock,16)[0]
        require(tree_digest(after,tree,archived)==pinblock[48:80],"independent digest mismatch")
        if name.startswith("damaged-"):
            bad=bytearray(after)
            if name=="damaged-root":
                bad[tree*BLOCK+90]^=1
            else:
                with fs.open("rb") as stream:
                    pins=evaluate(stream)["pins"]
                held=next(row for row in pins if row["slot"]==1 and row["valid"])
                at=held["files"][PATH]["extents"][0][2]
                require(after[at*BLOCK:at*BLOCK+len(old_package)]==capsule(0x3662),"candidate extent mismatch")
                bad[at*BLOCK+8]^=1
            fs.write_bytes(bad)
    if cut:
        cut_seq=[(1,1,2,0,"3611")] if fault==8 else ([trial,good] if fault==5 and
                 not name.startswith("damaged-") else [rollback])
        cold=run("-recover")
        outcome(cold,cut_seq,name+" recover")
        if name.startswith("damaged-"):
            require(b"EIDOLON_BOOTFS_REFUSE storage-binding" in cold,"corruption not refused")
        if fault==6:
            require(b"EIDOLON_TRIAL_JOURNAL_DEGRADED" in cold,"torn journal not detected")
    else:
        cold=initial
    live_verify=boot.read_bytes(),fs.read_bytes()
    settled={0:good,5:good,8:(1,1,2,0,"3611")}.get(fault,rollback)
    if name.startswith("damaged-"): settled=rollback
    outcome(run("-cold"),[settled],name+" cold")
    require((boot.read_bytes(),fs.read_bytes())==live_verify,"cold verification modified the media")
    with fs.open("rb") as stream:
        inspected=evaluate(stream)
        require(inspected["selected"]==settled[2],"independent live-head verification")
        archive=next((p for p in inspected["pins"] if p["valid"] and p["generation"]==settled[1]),None)
        require(archive is not None and bool(inspected["pin_quarantine"])==(name=="damaged-root"),
                "independent pin verification")
        extracted=root/(name+".eidb")
        export(stream,archive["files"][PATH],extracted)
        require(extracted.read_bytes()==capsule(int(settled[4],16)),"independent pin export")
        if timed:
            # The trial kernel stamps its own publications from the RTC,
            # which QEMU sets to host UTC: the package it replaced carries
            # the new time, the file it never touched keeps the format time.
            live=next(b for b in inspected["banks"] if b["valid"] and b["generation"]==settled[2])
            window=range(started-120*10**9,time.time_ns()+120*10**9)
            require(live["timestamps"] and live["published_ns"] in window,"trial kernel publication time")
            require(live["files"][PATH]["modified_ns"] in window and
                    live["files"][PATH]["created_ns"]==FORMATTED,"replaced package times")
            require(live["files"]["/system/proof"]["modified_ns"]==FORMATTED,"untouched file time")
    stamped=" with trial-kernel timestamps" if timed else ""
    print(f"{name}: exact boot pair and cold reopen{stamped} PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--timeout",type=float,default=50)
    p.add_argument("--only")
    args=p.parse_args()
    code,variables=firmware()
    cases=[("promote-4k",0,4096),("promote-512",0,512),("watchdog",1,4096),
           ("orphan-pin",2,4096),("wrong-root",3,4096),("wrong-uuid",4,4096),
           ("cut-pending",5,4096),("torn-pending",6,4096),("wrong-package",7,4096),
           ("cut-archive",8,4096),("full-catalog",0,4096),("damaged-root",5,4096),("damaged-package",5,4096),
           ("promote-timed",0,4096),("recover-512",0,512),("recover-4k",0,4096),
           ("recover-quarantine-512",0,512),("recover-quarantine-4k",0,4096),
           ("full-data-512",0,512),("full-data-4k",0,4096),
           ("cut-arm-512",9,512),("cut-arm-4k",9,4096),
           ("one-free-512",0,512),("one-free-4k",0,4096),
           ("two-free-512",0,512),("two-free-4k",0,4096),
           ("generation-limit-512",0,512),("generation-limit-4k",0,4096),
           ("journal-sequence-limit",0,4096),("journal-attempt-limit",0,4096),
           ("exact-counter-headroom",0,4096)]
    with tempfile.TemporaryDirectory(prefix="eidolon-m36-") as p,ThreadPoolExecutor(max_workers=3) as pool:
        jobs=[pool.submit(scenario,args,code,variables,Path(p),*case) for case in cases
              if args.only is None or args.only==case[0]]
        if not jobs: raise SystemExit("unknown --only case")
        for job in jobs: job.result()


if __name__=="__main__":
    main()
