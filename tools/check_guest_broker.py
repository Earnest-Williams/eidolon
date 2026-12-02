#!/usr/bin/env python3
"""Q35 broker restart test with one surviving ring-3 client and NVMe ledger."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
from pathlib import Path
import struct
import tempfile

from check_boot import firmware
from check_guest_packages import current
from check_guest_worker import boot, lose_newest_root
from check_trial import require
from inspect_efs import export
from mkefs import build_image

PROMPT=b"broker> "
PATH="/system/broker-ledger"


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid44-{logical}-") as d:
        root=Path(d)
        image=root/"state.raw"
        image.write_bytes(build_image(192,{"/system/keep":b"baseline"}))
        def check(s, cmd, result):
            return s.command(cmd,PROMPT,(result+"\r\n").encode())
        with boot(args,code,variables,root/"live",image,logical,f"m44-{logical}-live") as s:
            require(b"EIDOLON_BROKER_CLIENT ring3" in s.log and
                    b"EIDOLON_BROKER_BASELINE image=01 epoch=0001" in s.log,"profile startup")
            check(s,"query 17","refused 0")
            check(s,"fresh","ok 0 "+"0"*32)
            rejected=s.command("op\x1ben",PROMPT,b"input rejected: unsupported byte 0x1b")
            require(b"ok 1" not in rejected,"broker acted on rejected input")
            check(s,"open","ok 1")
            check(s,"read","ok 0")
            durable=image.read_bytes()
            msg=check(s,"add 17 4 before","retry 0")
            require(b"EIDOLON_BROKER_STOP vector=06" in msg and
                    b"EIDOLON_BROKER_DRAFT_DISCARDED" in msg and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in msg,"before-commit stop")
            require(image.read_bytes()==durable,"before-commit death wrote the disk")
            check(s,"alive","client step 4 handle 1")
            check(s,"read","stale 0")
            check(s,"query 17","absent 0")
            check(s,"open","ok 2")
            check(s,"add 17 4","ok 4")
            msg=check(s,"add 20 7 after","retry 0")
            require(b"EIDOLON_BROKER_STOP vector=06" in msg and
                    b"EIDOLON_BROKER_COMMITTED_REPLY_LOST" in msg and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0003" in msg,"post-commit stop")
            check(s,"alive","client step 9 handle 2")
            check(s,"add 20 7","stale 0")
            check(s,"query 20","ok 11")
            check(s,"query 17","ok 4")
            check(s,"open","ok 3")
            durable=image.read_bytes()
            check(s,"add 20 7","ok 11")
            check(s,"add 20 8","conflict 0")
            require(image.read_bytes()==durable,"replayed/conflicting request wrote the disk")
            msg=check(s,"swap bad","refused 3")
            require(b"EIDOLON_BROKER_REJECT kept image=01 epoch=0003" in msg,"fallback not reported")
            check(s,"read","ok 11")
            require(image.read_bytes()==durable,"failed readiness changed the disk")
            msg=check(s,"swap good","ok 4")
            require(b"EIDOLON_BROKER_SWITCH image=02 epoch=0004" in msg,"candidate not promoted")
            check(s,"alive","client step 18 handle 3")
            check(s,"read","stale 0")
            check(s,"open","ok 4")
            check(s,"read","ok 11")
            check(s,"add 30 2","ok 13")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        gen,files=current(image)
        require(gen==4,"wrong number of durable publications")
        with image.open("rb") as f:
            export(f,files[PATH],root/"ledger")
        exact=b"EIDBRK2\0"+b"".join(struct.pack("<QQQ",*row)+bytes(16) for row in [(17,4,4),(20,7,11),(30,2,13)])
        require((root/"ledger").read_bytes()==exact,"unexpected bytes in durable ledger")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,f"m44-{logical}-cold") as s:
            check(s,"resume "+"0"*32,"ok 0 "+"0"*32)
            check(s,"open","ok 1")
            check(s,"read","ok 13")
            check(s,"query 20","ok 11")
            check(s,"add 20 7","ok 11")
            check(s,"read","ok 13")
            check(s,"query 99","absent 0")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(image.read_bytes()==before,"cold replay wrote the disk")
        print(f"Q35 storage broker {logical}: surviving client, revoked handles, both crash windows, fallback, idempotent cold replay PASS",flush=True)


def lineage_recovery(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix="eid103-single-") as d:
        root=Path(d)
        image=root/"disk.raw"
        image.write_bytes(build_image(192, {"/system/keep":b"base"}))
        old="0"*32
        def check(s, cmd, result):
            return s.command(cmd,PROMPT,(result+"\r\n").encode())

        with boot(args,code,variables,root/"old",image,logical,"single-old") as s:
            check(s,"fresh","ok 0 "+old)
            check(s,"open","ok 1")
            check(s,"add 7 3","ok 3")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(lose_newest_root(image)==2,"wrong publication damaged")

        with boot(args,code,variables,root/"new",image,logical,"single-new") as s:
            check(s,"resume "+old,"ok 0 "+old)
            check(s,"query 7","resync 0")
            check(s,"open","ok 1")
            check(s,"add 7 3","resync 0")
            out=s.command("fresh",PROMPT,b"ok 0 ")
            token=re.search(rb"ok 0 ([0-9a-f]{32})\r?\n",out)
            require(token and token[1].decode()!=old,"scope did not rotate")
            fresh=token[1].decode()
            check(s,"open","ok 1")
            check(s,"add 7 3","ok 3")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,"single-cold") as s:
            check(s,"resume "+old,"ok 0 "+old)
            check(s,"query 7","resync 0")
            check(s,"resume "+fresh,"ok 0 "+fresh)
            check(s,"query 7","ok 3")
            s.command("quit",b"EIDOLON_BROKER_DONE")
        require(image.read_bytes()==before and current(image)[0]==2,"recovery or receipt lookup published twice")
        print(f"M103 counter scope {logical}: historical replay refused, fresh receipt recovered cold PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    args=p.parse_args()
    args.selector="guest-broker"
    args.prompt=PROMPT
    code,variables=firmware()
    widths=[args.only] if args.only else [512,4096]
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(case,args,code,variables,w) for case in (exercise,lineage_recovery) for w in widths]:
            job.result()


if __name__=="__main__":
    main()
