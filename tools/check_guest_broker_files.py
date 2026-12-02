#!/usr/bin/env python3
"""Verify actual file appends and scoped handles through Q35 broker replacement."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
import re
from pathlib import Path
import struct
import tempfile

from check_boot import firmware
from check_guest_broker import PROMPT
from check_guest_packages import current
from check_guest_worker import boot, lose_newest_root
from check_trial import require
from inspect_efs import export
from mkefs import build_image

TARGET="/work/logs/a"
OTHER="/work/logs/b"
LEDGER="/system/broker-file-receipts"
SECRET="/system/keep"


def row(op, path, payload, size):
    key=path.encode("ascii")
    bound=b"APPEND1\0"+struct.pack("<Q",len(key))+key+payload
    return struct.pack("<Q",op)+hashlib.sha256(bound).digest()+struct.pack("<Q",size)


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid45-{logical}-") as d:
        root=Path(d)
        disk=root/"state.raw"
        prefix=b"a"*4079+b"edge!"
        data=b"0123456789abcdefghijkl"
        disk.write_bytes(build_image(192,{TARGET:prefix,OTHER:b"other",SECRET:b"private"},["/workbench"]))
        def check(s, cmd, result):
            return s.command(cmd,PROMPT,(result+"\r\n").encode())
        def read(s, offset, expect):
            check(s,f"read {offset}",f"ok {len(expect)}"+(" "+expect.hex() if expect else ""))
        with boot(args,code,variables,root/"live",disk,logical,f"m45-{logical}-live") as s:
            require(b"scoped file broker" in s.log,"wrong EFI profile")
            check(s,"fresh","ok 0 "+"0"*32)
            baseline=disk.read_bytes()
            for path in ["/system/keep","../system/keep","logs/../../system/keep",
                         "logs//a","logs/./a","logs","/workbench/private"]:
                check(s,"open "+path,"refused 0")
            check(s,"use 999","selected 999")
            check(s,"stat","stale 0")
            require(disk.read_bytes()==baseline,"denied operations wrote disk")
            check(s,"open logs/a","ok 1")
            check(s,"open logs/b","ok 2")
            read(s,0,b"other")
            check(s,"close","ok 0")
            check(s,"use 2","selected 2")
            check(s,"read","stale 0")
            check(s,"use 1","selected 1")
            check(s,"stat","ok 4084")
            check(s,"read -1","refused 0")
            check(s,"append 90 unintended typo","refused 0")
            read(s,4079,b"edge!")
            out=check(s,"append 17 "+data.decode()+" before","retry 0")
            require(b"EIDOLON_BROKER_DRAFT_DISCARDED" in out,"did not stop with an open draft")
            check(s,"alive","client step 16 handle 1")
            check(s,"query 17","absent 0")
            check(s,"stat","stale 0")
            require(disk.read_bytes()==baseline,"staged append or its receipt reached disk")
            check(s,"open logs/a","ok 3")
            read(s,4079,b"edge!")
            out=check(s,"append 17 "+data.decode()+" after","retry 0")
            require(b"EIDOLON_BROKER_COMMITTED_REPLY_LOST" in out,"did not lose committed reply")
            check(s,"query 17","ok 4106")
            check(s,"read","stale 0")
            check(s,"open logs/a","ok 4")
            read(s,4079,b"edge!"+data)
            check(s,"append 18 !","ok 4107")
            after=disk.read_bytes()
            check(s,"append 17 "+data.decode(),"ok 4106")
            check(s,"append 17 DIFFERENT","conflict 0")
            check(s,"open logs/b","ok 5")
            check(s,"append 17 "+data.decode(),"conflict 0")
            read(s,0,b"other")
            check(s,"use 4","selected 4")
            check(s,"swap bad","refused 3")
            read(s,4079,b"edge!"+data+b"!")
            require(disk.read_bytes()==after,"replay, conflict, or bad promotion wrote the disk")
            check(s,"swap good","ok 4")
            check(s,"stat","stale 0")
            check(s,"open logs/new","ok 6")
            check(s,"stat","absent 0")
            check(s,"append 19 newly-created","ok 13")
            read(s,0,b"newly-created")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        gen,files=current(disk)
        require(gen==4,"expected one EFS generation per unique committed mutation")
        expected={TARGET:prefix+data+b"!",OTHER:b"other",SECRET:b"private","/work/logs/new":b"newly-created",
                  LEDGER:b"EIDBFS3\0"+row(17,TARGET,data,4106)+bytes(16)+row(18,TARGET,b"!",4107)+bytes(16)+
                         row(19,"/work/logs/new",b"newly-created",13)+bytes(16)}
        with disk.open("rb") as f:
            for i,(path,content) in enumerate(expected.items()):
                dest=root/f"export-{i}"
                export(f,files[path],dest)
                require(dest.read_bytes()==content,"independent export mismatch: "+path)
        unchanged=disk.read_bytes()
        with boot(args,code,variables,root/"cold",disk,logical,f"m45-{logical}-cold") as s:
            check(s,"resume "+"0"*32,"ok 0 "+"0"*32)
            check(s,"query 17","ok 4106")
            check(s,"open logs/a","ok 1")
            check(s,"append 17 "+data.decode(),"ok 4106")
            check(s,"stat","ok 4107")
            read(s,4096,(prefix+data+b"!")[4096:])
            read(s,4107,b"")
            check(s,"query 99","absent 0")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(disk.read_bytes()==unchanged,"cold replay modified the disk")
        print(f"Q35 scoped files {logical}: scope, stale handles, crossed 4 KiB boundary, two broker faults, atomic receipts, cold replay PASS",flush=True)


def lineage_recovery(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix="eid103-single-") as d:
        root=Path(d)
        image=root/"disk.raw"
        image.write_bytes(build_image(192, {TARGET:b"A:"}, ["/system"]))
        old="0"*32
        def check(s, cmd, result):
            return s.command(cmd,PROMPT,(result+"\r\n").encode())

        with boot(args,code,variables,root/"old",image,logical,"single-old") as s:
            check(s,"fresh","ok 0 "+old)
            check(s,"open logs/a","ok 1")
            check(s,"append 7 same","ok 6")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(lose_newest_root(image)==2,"wrong publication damaged")

        with boot(args,code,variables,root/"new",image,logical,"single-new") as s:
            check(s,"resume "+old,"ok 0 "+old)
            check(s,"query 7","resync 0")
            check(s,"open logs/a","ok 1")
            check(s,"append 7 same","resync 0")
            out=s.command("fresh",PROMPT,b"ok 0 ")
            token=re.search(rb"ok 0 ([0-9a-f]{32})\r?\n",out)
            require(token and token[1].decode()!=old,"scope did not rotate")
            fresh=token[1].decode()
            check(s,"open logs/a","ok 2")
            check(s,"append 7 same","ok 6")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,"single-cold") as s:
            check(s,"resume "+old,"ok 0 "+old)
            check(s,"query 7","resync 0")
            check(s,"resume "+fresh,"ok 0 "+fresh)
            check(s,"query 7","ok 6")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(image.read_bytes()==before and current(image)[0]==2,"recovery or receipt lookup published twice")
        print(f"M103 single-file scope {logical}: historical replay refused, fresh receipt recovered cold PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    args=p.parse_args()
    args.selector="guest-broker-files"
    args.prompt=PROMPT
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(case,args,code,variables,w) for case in (exercise,lineage_recovery) for w in ([args.only] if args.only else [512,4096])]:
            job.result()


if __name__=="__main__":
    main()
