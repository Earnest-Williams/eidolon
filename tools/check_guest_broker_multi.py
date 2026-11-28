#!/usr/bin/env python3
"""Q35 two-client scoped handles, restart identities, and receipt saturation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
from pathlib import Path
import struct
import tempfile

from check_boot import firmware
from check_guest_broker import PROMPT
from check_guest_broker_files import row
from check_guest_packages import current
from check_guest_worker import boot
from check_trial import require
from inspect_efs import export
from mkefs import build_image

A="/work/a/journal"
B="/work/b/journal"
RA="/system/broker-receipts-a"
RB="/system/broker-receipts-b"
REG="/system/broker-client-namespaces"


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid46-{logical}-") as d:
        root=Path(d)
        image=root/"disk.raw"
        image.write_bytes(build_image(192,{A:b"A:",B:b"B:"},["/system"]))
        def check(s, cmd, result):
            return s.command(cmd,PROMPT,(result+"\r\n").encode())
        def select(s,lane):
            out=check(s,":"+lane.lower(),"EIDOLON_BROKER_SELECTED "+lane)
            require(f"[{lane}] broker> ".encode() in out,"selection did not switch prompt")
        with boot(args,code,variables,root/"live",image,logical,f"m46-{logical}-live") as s:
            require(b"multi-client file broker" in s.log and b"[A] broker> " in s.log
                    and bytes(s.log).count(b"EIDOLON_BROKER_ENDPOINT_READY caller-owned mount")==1,
                    "shared resident broker endpoint missing")
            check(s,"open journal","ok 1")
            select(s,"B")
            check(s,"open journal","ok 2")
            check(s,"use 1","selected 1")
            check(s,"stat","stale 0")
            check(s,"use 2","selected 2")
            check(s,"read","ok 2 423a")
            check(s,"open ../a/journal","refused 0")
            check(s,"swap good","refused 0")
            select(s,"A")
            check(s,"use 2","selected 2")
            check(s,"stat","stale 0")
            check(s,"use 1","selected 1")
            out=check(s,"append 7 alpha after","retry 0")
            require(b"EIDOLON_BROKER_COMMITTED_REPLY_LOST" in out and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out,"lost reply was not recovered")
            select(s,"B")
            check(s,"alive","client step 5 handle 2")
            check(s,"stat","stale 0")
            check(s,"query 7","absent 0")
            check(s,"open journal","ok 3")
            check(s,"append 7 beta","ok 6")
            check(s,"query 7","ok 6")
            select(s,"A")
            check(s,"alive","client step 3 handle 1")
            check(s,"query 7","ok 7")
            check(s,"open journal","ok 4")
            check(s,"append 7 alpha","ok 7")
            check(s,"append 7 wrong","conflict 0")
            a_page_return=b"EIDOLON_BROKER_FRAMES_RETURN owner=0000000000000001 pages=6"
            b_page_return=b"EIDOLON_BROKER_FRAMES_RETURN owner=0000000000000002 pages=6"
            stopped=check(s,"quit","EIDOLON_BROKER_CLIENT_STOP A")
            require(a_page_return in stopped and b_page_return not in bytes(s.log),
                    "client exit did not return just its own frames")
            select(s,"B")
            check(s,"read","ok 6 423a62657461")
            select(s,"A")
            started=check(s,":restart","EIDOLON_BROKER_CLIENT A namespace=0000000000000001")
            require(b"EIDOLON_BROKER_FRAMES_TAKE owner=" in started and
                    b"EIDOLON_BROKER_FRAMES_TAKE owner=0000000000000001" not in started and
                    b_page_return not in bytes(s.log),
                    "restart reused the retired owner or moved the peer")
            check(s,"alive","client step 0 handle 0")
            check(s,"query 7","ok 7")
            check(s,"use 4","selected 4")
            check(s,"stat","stale 0")
            check(s,":new","EIDOLON_BROKER_CLIENT A namespace=0000000000000002")
            check(s,"query 7","absent 0")
            check(s,"open journal","ok 5")
            check(s,"append 7 fresh","ok 12")
            lifecycle=rb"EIDOLON_BROKER_FRAMES_(TAKE|RETURN) owner=([0-9a-f]+) pages=6"
            rejected=check(s,":bad","EIDOLON_BROKER_REJECT kept image=01 epoch=0002")
            events=re.findall(lifecycle,rejected)
            require(len(events)==2 and events[0][0]==b"TAKE" and events[1]==(b"RETURN",events[0][1]),
                    "rejected candidate did not release exactly its own pages")
            check(s,"stat","ok 12")
            switched=check(s,":good","EIDOLON_BROKER_SWITCH image=02 epoch=0003")
            events=re.findall(lifecycle,switched)
            require(len(events)==2 and events[0][0]==b"TAKE" and events[1][0]==b"RETURN"
                    and events[0][1]!=events[1][1], "retired service was not released or was reallocated")
            check(s,"stat","stale 0")
            select(s,"B")
            check(s,"query 7","ok 6")
            check(s,"open journal","ok 6")
            check(s,"read","ok 6 423a62657461")
            quit_log=s.command(":quit",b"EIDOLON_BROKER_DONE")
            require(b_page_return in quit_log,"broker shutdown leaked the peer's leases")
        gen,files=current(image)
        expected={A:b"A:alphafresh",B:b"B:beta",
                  RA:b"EIDBFS2\0"+row(7,A,b"alpha",7)+struct.pack("<Q",1)+row(7,A,b"fresh",12)+struct.pack("<Q",2),
                  RB:b"EIDBFS2\0"+row(7,B,b"beta",6)+struct.pack("<Q",1),
                  REG:b"EIDBNS1\0"+struct.pack("<QQ",2,1)}
        require(gen==5,"unexpected number of publications")
        with image.open("rb") as f:
            for j,(path,content) in enumerate(expected.items()):
                dest=root/f"export-{j}"
                export(f,files[path],dest)
                require(dest.read_bytes()==content,"independent export mismatch: "+path)
        baseline=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,f"m46-{logical}-cold") as s:
            require(b"A namespace=0000000000000002" in s.log and
                    b"B namespace=0000000000000001" in s.log,"wrong cold namespaces")
            check(s,"query 7","ok 12")
            check(s,"open journal","ok 1")
            check(s,"append 7 fresh","ok 12")
            check(s,"append 7 alpha","conflict 0")
            select(s,"B")
            check(s,"query 7","ok 6")
            check(s,"open journal","ok 2")
            check(s,"append 7 beta","ok 6")
            s.command(":quit",b"EIDOLON_BROKER_DONE")
        require(image.read_bytes()==baseline,"cold replay changed the disk")
        # Full A ledger, no B entries: both the oldest retry and B's independent
        # ability to publish must survive refusal of a new A append.
        full=root/"full.raw"
        records=b"".join(row(i,A,b"x",i)+struct.pack("<Q",1) for i in range(1,65))
        full.write_bytes(build_image(192,{A:b"x"*64,B:b"",RA:b"EIDBFS2\0"+records},["/system"]))
        before=full.read_bytes()
        with boot(args,code,variables,root/"full",full,logical,f"m46-{logical}-full") as s:
            check(s,"open journal","ok 1")
            check(s,"append 65 y","limit 0")
            check(s,"query 65","absent 0")
            check(s,"append 1 x","ok 1")
            check(s,"stat","ok 64")
            require(full.read_bytes()==before,"saturated receipt test changed the disk")
            select(s,"B")
            check(s,"open journal","ok 2")
            check(s,"append 65 y","ok 1")
            s.command(":quit",b"EIDOLON_BROKER_DONE")
        require(current(full)[0]==2,"saturation was not isolated per client lane")
        # Several ordinary output calls per serial input. Both lanes exceed
        # the per-input trap cap in aggregate, without writing to the volume.
        paced=root/"paced.raw"
        paced.write_bytes(build_image(192,{A:b"A:",B:b"B:"},["/system"]))
        before=paced.read_bytes()
        with boot(args,code,variables,root/"paced",paced,logical,f"m62-{logical}-paced") as s:
            for repeat in range(8):
                for lane in ("A","B"):
                    if repeat or lane=="B":
                        select(s,lane)
                    for _ in range(12):
                        check(s,"alive","client step 0 handle 0")
            s.command(":quit",b"EIDOLON_BROKER_DONE")
        require(paced.read_bytes()==before,"ordinary input budget test modified the disk")
        print(f"Q35 multi-client broker {logical}: independent request 7, live peer, resident endpoint, leased client and service teardown, restart, cold replay and isolated saturation PASS",flush=True)
        print(f"Q35 broker input {logical}: 96 ordinary inputs per lane, alternating consoles, no disk writes PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    args=p.parse_args()
    args.selector="guest-broker-multi"
    args.prompt=PROMPT
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in ([args.only] if args.only else [512,4096])]:
            job.result()


if __name__=="__main__":
    main()
