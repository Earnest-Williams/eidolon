#!/usr/bin/env python3
"""Verify native storage, named software, interrupted publication, and cold boot."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import struct
import tempfile

from check_boot import firmware
from check_generations import launch, sha, identity, write_slot, PREFIX, RUN
from check_trial import config, health, journal, require
from check_txn import replace, sector_range

S=512
TAG=b"EIDOLON_M33_OBJECT_BOOT"
FIRST=384
IMPORT=449
ATTEMPT=481
NAMES=(b"apps/hello.eidb",b"apps/support.bin")
END=re.compile(rb"EIDOLON_OBJECT_STABLE.*\n.*EIDOLON_BLOCK_DONE|EIDOLON_GENERATION_STOP reason=cut-(?:after-payload-flush|torn-publication)",re.S)


def capsule(number):
    # PUSH constant, PRINT, END. Each test imports unique source bytes.
    return b"EID\x01\x01\x05\x01"+struct.pack("<H",number)+b"\x04\xff"


def manifest(files):
    entries=b"".join(struct.pack("<24sI4x32s",name,len(content),sha(content))
                     for name,content in zip(NAMES,files))
    return (struct.pack("<8sI4x",b"EIDOBJ01",len(files))+entries).ljust(272,b"\0")


def make_state(n,cpu,parent,files):
    return (struct.pack("<QBB6x",n,cpu,0)+parent).ljust(128,b"\0")+manifest(files)+bytes(112)


def place(raw,start,arr):
    for at,b in enumerate(arr):
        off=(start+at*8)*S
        raw[off:off+len(b)]=b


def scenario(args,code,vars,root, name, feature, failure):
    nsid=7 if name=="namespace-7" else 1
    seed=(args.build_dir/"object-seed/BOOTX64.EFI").read_bytes()
    require(seed.count(PREFIX)==1 and len(seed)<=65536,"invalid seed")
    off=seed.index(PREFIX)+len(PREFIX)
    require(seed[off:off+3]==b"\x01\x00\x00","invalid profile")
    next_image=seed[:off]+bytes([2,feature,0])+seed[off+3:]
    token=int.from_bytes(sha(name.encode())[:2],"little")
    old=(capsule(0xbeef),hashlib.shake_256(b"old support").digest(601))
    new=(capsule(token),hashlib.shake_256(name.encode()).digest(1337))
    old_state=make_state(1,0,b"",old)
    old_id=identity(seed,1,old_state)
    new_state=make_state(2,feature,old_id[:32]+old_id[40:],new)
    new_id=identity(next_image,2,new_state)
    raw=bytearray(2048*S)
    raw[:len(TAG)]=TAG
    lba,cfg=config(0,(len(seed),len(seed)))
    cfg=bytearray(cfg)
    cfg[16:19]=bytes((1,2 if failure=="watchdog" else 0,
                         1 if failure=="cut" else 2 if failure=="torn" else 0))
    write_slot(raw,0,seed,old_state)
    place(raw,FIRST,old)
    place(raw,IMPORT,new)
    raw[sector_range(448)]=manifest(new).ljust(S,b"\0")
    raw=replace(raw,(lba,bytes(cfg)),journal(1,0,0,old_id))
    disk=root/(name+".raw")
    disk.write_bytes(raw)
    cpu="Haswell" if feature==2 else "Haswell,-avx2"

    def run(suffix="",cut=False):
        return launch(args,code,vars,root/(name+suffix),disk,cpu,name+suffix,
                      selector="object-selector",terminal=END,prefix=args.transport+"-object",
                      power_cut=cut,transport=args.transport,nsid=nsid)

    def verify_log(log,sequence):
        gens=[(int(g),int(trial),image) for g,_,_,trial,image in [m.groups() for m in RUN.finditer(log)]]
        want=[(g,t,(old_id if g==1 else new_id)[:32].hex().encode()) for g,t in sequence]
        require(gens==want,f"{name}: booted {gens}, wanted {want}")
        require(log.count(b"EIDOLON_OBJECT_EXEC apps/hello.eidb")==len(sequence),f"{name}: missing software execution")
        require(log.count(b"EIDOLON_KERNEL_OK post-exit-boot-services")==len(sequence),f"{name}: firmware boundary")
        if args.transport=="nvme":
            require(log.count(f"EIDOLON_NVME_NATIVE_READY ns={nsid:08x}".encode())==len(sequence),
                    f"{name}: no native NVMe path to selected namespace")
        execs=re.findall(rb"(?m)^([0-9a-f]{4})\r?\nEIDOLON_OBJECT_EXEC",log)
        require(execs==[f"{(0xbeef if g==1 else token):04x}".encode() for g,_ in sequence],f"{name}: wrong disk-loaded software result {execs}")
        reported=re.findall(rb"(?m)^EIDOLON_OBJECT name=(\S+) bytes=([0-9a-f]+) sha256=([0-9a-f]{64})",log)
        expected=[(key,f"{len(value):04x}".encode(),sha(value).hex().encode())
                  for g,_ in sequence for key,value in zip(NAMES,(old if g==1 else new))]
        require(reported==expected,f"{name}: wrong named software {reported}")

    first=run(cut=failure in ("cut","torn"))
    expected=bytearray(raw)
    expected[ATTEMPT*S]=1
    write_slot(expected,1,next_image,new_state)
    place(expected,FIRST+32,new)
    if failure in ("cut","torn"):
        verify_log(first,[(1,0)])
        if failure=="torn":
            at,record=journal(2,1,1,old_id,new_id)
            expected=replace(expected,(at,record[:-1]+bytes([record[-1]^0xa5])))
        require(b"EIDOLON_GENERATION_STAGED" not in first,"cut did not prevent publication")
    elif failure=="watchdog":
        verify_log(first,[(1,0),(2,1),(1,0)])
        require(b"injected-pre-health" in first and b"EIDOLON_TRIAL_PROMOTED" not in first,"failed trial was promoted")
        expected=replace(expected,journal(3,1,2,old_id,new_id),journal(4,1,0,old_id))
    else:
        verify_log(first,[(1,0),(2,1),(2,0)])
        require(first.count(b"EIDOLON_TRIAL_PROMOTED")==1,"updated OS never promoted")
        expected=replace(expected,journal(3,1,2,old_id,new_id),journal(4,1,0,new_id),health(1,new_id))
    got=disk.read_bytes()
    require(got==expected, f"{name}: disk did not match reference at LBA "
            f"{next((i//S for i,(a,b) in enumerate(zip(got,expected)) if a!=b),-1)}")
    cold=run("-cold")
    verify_log(cold,[(1 if failure else 2,0)])
    require(disk.read_bytes()==expected and b"EIDOLON_GENERATION_STAGED" not in cold,
            f"{name}: cold boot modified disk")
    print(f"{args.transport}/{name}: PASS (whole disk and cold boot)",flush=True)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    ap.add_argument("--machine",required=True)
    ap.add_argument("--build-dir",type=Path,required=True)
    ap.add_argument("--timeout",type=float,default=42)
    ap.add_argument("--transport",choices=("virtio","nvme"),default="virtio")
    args=ap.parse_args()
    code,variables=firmware()
    cases=[("commit",2,""),("masked",1,""),("before-publish",2,"cut"),
           ("torn-publication",2,"torn"),("watchdog",2,"watchdog")]
    if args.transport=="nvme": cases.append(("namespace-7",2,""))
    with tempfile.TemporaryDirectory(prefix="eidolon-m33-") as p, ThreadPoolExecutor(max_workers=3) as pool:
        jobs=[pool.submit(scenario,args,code,variables,Path(p),*case) for case in cases]
        for task in jobs: task.result()


if __name__=="__main__":
    main()
