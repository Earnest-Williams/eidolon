#!/usr/bin/env python3
"""Ordinary native Luau draft recovery, controller receipts, and cold replay."""
import argparse
import json
from concurrent.futures import ThreadPoolExecutor
import os
import re
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_packages import current, inbox
from check_guest_worker import TOP, boot, lose_newest_root
from check_trial import require
from inspect_efs import evaluate, export
from mkefs import build_image

PROMPT = b"luau> "
SCRIPT = 'fs.begin(); fs.write("nested/notes","abc"); fs.write_at("nested/notes",3,"def"); fs.seal()'


def profile(args, selector):
    return argparse.Namespace(**vars(args), selector=selector)


def exercise(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid91-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {"/work/start": b"base", "/work/nested/seed": b""}, ["/system"]))
        live = profile(args, "guest-native-broker-fs-test")
        prod = profile(args, "guest-native-broker-fs")
        with boot(live,code,variables,root/"live",disk,sector,f"m91-{sector}-live") as s:
            s.command("fs-cut-after",TOP,b"armed after write")
            s.command("fs-commit-cut-after",TOP,b"armed after commit")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('assert(journal==nil and fs.commit==nil); sentinel=917; print(fs.read("start"))',
                      PROMPT,b"base\r\n")
            out=s.command(SCRIPT,PROMPT,b"EIDOLON_NATIVE_FS_BROKER_REPLY_LOST")
            require(b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out,"draft path did not restart broker")
            s.command('print(sentinel,fs.read("nested/notes"),fs.generation())',PROMPT,b"917\tabcdef\t1\r\n")
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("generation",TOP,b"generation 0001")
            out = s.command("receipt 73", TOP, b"EIDOLON_NATIVE_FS_ABSENT")
            require(b"state=failed" in out, "current-lineage absence did not report state=failed")
            out=s.command("commit 73",TOP,b"EIDOLON_NATIVE_FS_QUERY_REQUIRED id=0000000000000049")
            require(b"EIDOLON_BROKER_SWITCH image=01 epoch=0003" in out,"publication did not restart broker")
            s.command("receipt 73",TOP,b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000049 generation=0002")
            s.command("commit 73",TOP,b"EIDOLON_NATIVE_FS_RECEIPT")
            s.command("generation",TOP,b"generation 0002")
        generation, files=current(disk)
        require(generation==2,"expected one published generation")
        with disk.open("rb") as f:
            for key, expected in (("/work/nested/notes",b"abcdef"),("/system/native-fs-receipts",None)):
                dest=root/("export-"+key.rsplit("/",1)[1])
                export(f,files[key],dest)
                data=dest.read_bytes()
                if expected is not None:
                    require(data==expected,"file publication mismatch")
                else:
                    require(len(data)==80 and data[:8]==b"EIDNFS3\0" and
                        int.from_bytes(data[8:16],"little")==73 and int.from_bytes(data[16:24],"little")==2,
                        "receipt not persisted in the same generation")
        before=disk.read_bytes()
        with boot(prod,code,variables,root/"cold",disk,sector,f"m91-{sector}-cold") as s:
            s.command("fs-cut-after",TOP,b"unknown command")
            s.command("commit 73",TOP,b"EIDOLON_NATIVE_FS_RECEIPT")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('print(fs.read("nested/notes"))',PROMPT,b"abcdef\r\n")
            s.command(SCRIPT,PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("commit 73",TOP,b"EIDOLON_NATIVE_FS_RECEIPT")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('fs.begin(); fs.write("nested/notes","different"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("commit 73",TOP,b"EIDOLON_NATIVE_FS_CONFLICT")
            s.command("discard",TOP,b"draft discarded")
            s.command("generation",TOP,b"generation 0002")
        require(disk.read_bytes()==before,"cold conflicting replay wrote to disk")
        print(f"M91 {sector}: ordinary fs draft survives replacement; controller receipt, cold conflict and one publication PASS",flush=True)


def fence(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid91-fence-") as tmp:
        root=Path(tmp)
        disk=root/"disk.raw"
        disk.write_bytes(build_image(192,{"/work/start":b"base"},["/system"]))
        fixture=profile(args,"guest-native-broker-fs-fence")
        with boot(fixture,code,variables,root/"fence",disk,sector,f"m91-{sector}-fence") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('fs.begin(); fs.write("start","new"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            out=s.command("commit 81",TOP,b"EIDOLON_NATIVE_FS_QUERY_REQUIRED")
            require(b"publication-ack-lost" in out,"durability acknowledgement fault missing")
            out=s.command("receipt 81",TOP,b"EIDOLON_NATIVE_FS_STORAGE")
            require(b"recovery-flush-failed" in out and b"EIDOLON_BROKER_SWITCH" not in out,
                    "unfenced receipt query was allowed")
            out=s.command("receipt 81",TOP,b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000051 generation=0002")
            require(b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out,"fenced replacement missing")
            s.command("commit 81",TOP,b"EIDOLON_NATIVE_FS_RECEIPT")
            s.command("generation",TOP,b"generation 0002")
        generation,files=current(disk)
        require(generation==2,"uncertain publication applied more than once")
        with disk.open("rb") as f:
            dest=root/"published"
            export(f,files["/work/start"],dest)
            require(dest.read_bytes()==b"new","unexpected fenced publication")
        print(f"M91 {sector}: ordinary fs receipt withheld until recovery fence and broker probe PASS",flush=True)


def ingress(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid92-ingress-") as tmp:
        root=Path(tmp)
        disk=root/"disk.raw"
        disk.write_bytes(build_image(224,{"/work/start":b"base"},["/system"]))
        fixture=profile(args,"guest-native-broker-fs-test")
        prod=profile(args,"guest-native-broker-fs")
        stage=inbox("1",{"main.luau":b"return 42\n"},name="answer")
        with boot(fixture,code,variables,root/"live",disk,sector,f"m92-{sector}-ingress") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command("fs.begin()",PROMPT)
            for folder in ("inbox","inbox/answer","inbox/answer/1"):
                s.command(f'fs.mkdir("{folder}")',PROMPT)
            for path, data in stage.items():
                path=path.removeprefix("/work/")
                for off in range(0,len(data),80):
                    payload=json.dumps(data[off:off+80].decode())
                    s.command(f'fs.write_at("{path}",{off},{payload})',PROMPT)
            s.command("fs.seal()",PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("install-checked answer 1",TOP,b"worker-draft-pending")
            s.command("generation",TOP,b"generation 0001")
            s.command("commit 17",TOP,b"PUBLISHED generation=0002")
            s.command("fs-package-cut-after",TOP,b"armed after package read")
            out=s.command('install-checked answer 1 require("answer")==42',TOP,b"INSTALLED answer 1 generation=0003")
            require(b"EIDOLON_NATIVE_FS_BROKER_REPLY_LOST" in out and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out,
                    "read did not survive broker replacement in the package health worker")
            s.command("receipt 17",TOP,b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000011 generation=0002")
        before=disk.read_bytes()
        with boot(prod,code,variables,root/"cold",disk,sector,f"m92-{sector}-package-cold") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('print(require("answer"),fs.generation())',PROMPT,b"42\t3\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        require(disk.read_bytes()==before,"cold package lookup changed disk")
        print(f"M92 {sector}: brokered source ingress, checked package read survives replacement, cold module PASS",flush=True)


def rollover(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid93-rollover-") as tmp:
        root=Path(tmp)
        disk=root/"disk.raw"
        disk.write_bytes(build_image(192,{"/work/start":b"seed"},["/system"]))
        test=profile(args,"guest-native-broker-fs-test")
        prod=profile(args,"guest-native-broker-fs")
        def stage(s, value):
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command(f'fs.begin(); fs.write("start","{value}"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
        def status(s, verb, id, result, generation=0):
            marker=f"EIDOLON_NATIVE_FS_{result} id={id:016x} generation={generation:04x}"
            return s.command(f"{verb} {id}",TOP,marker.encode())
        with boot(test,code,variables,root/"live",disk,sector,f"m93-{sector}-rollover") as s:
            for i in range(1,65):
                stage(s,i)
                s.command(f"commit {2*i}",TOP,f"PUBLISHED generation={i+1:04x}".encode())
            status(s,"receipt",2,"RECEIPT",2)
            status(s,"receipt",128,"RECEIPT",65)
            status(s,"receipt",130,"ABSENT")
            s.command("fs-commit-cut-before",TOP,b"armed before publication")
            stage(s,65)
            out=status(s,"commit",130,"QUERY_REQUIRED")
            require(b"cut before superblock publication" in out,"missed pre-publication cut")
            status(s,"receipt",130,"ABSENT")
            status(s,"receipt",2,"RECEIPT",2)
            s.command("generation",TOP,b"generation 0041")
            s.command("fs-commit-cut-after",TOP,b"armed after commit")
            stage(s,65)
            out=status(s,"commit",130,"QUERY_REQUIRED")
            require(b"retained resident outcome" in out,"missed post-publication cut")
            status(s,"receipt",130,"RECEIPT",66)
            status(s,"receipt",2,"RETIRED")
            status(s,"receipt",4,"RECEIPT",3)
            stage(s,"must-not-publish")
            status(s,"commit",2,"RETIRED")
            status(s,"commit",129,"RETIRED")  # a skipped ID below the high-water mark
            s.command("discard",TOP,b"draft discarded")
            stage(s,66)
            s.command("commit",TOP,b"PUBLISHED generation=0043 id=0000000000000083")
            status(s,"receipt",4,"RETIRED")
            status(s,"receipt",6,"RECEIPT",4)
        before=disk.read_bytes()
        generation,files=current(disk)
        require(generation==67,"rollover produced an extra or missing generation")
        with disk.open("rb") as f:
            dest=root/"ledger"
            export(f,files["/system/native-fs-receipts"],dest)
            data=dest.read_bytes()
            require(len(data)==8+64*72 and data[:8]==b"EIDNFS3\0","ledger grew or format changed")
            keys=[int.from_bytes(data[i:i+8],"little") for i in range(8,len(data),72)]
            require(keys==list(range(6,131,2))+[131],"incorrect retained window")
        with boot(prod,code,variables,root/"cold",disk,sector,f"m93-{sector}-rollover-cold") as s:
            status(s,"receipt",131,"RECEIPT",67)
            status(s,"receipt",130,"RECEIPT",66)
            status(s,"receipt",2,"RETIRED")
            status(s,"receipt",132,"ABSENT")
            stage(s,"cold-replay")
            status(s,"commit",2,"RETIRED")
            status(s,"commit",131,"CONFLICT")
            s.command("discard",TOP,b"draft discarded")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('print(fs.read("start"))',PROMPT,b"66\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        require(disk.read_bytes()==before,"cold retired-ID replay wrote to the disk")
        print(f"M93 {sector}: bounded receipt rollover, atomic before/after cuts, retired-ID refusal and cold replay PASS",flush=True)


def lineage_recovery(args, code, variables, sector):
    """Identical bytes and ID in a new lineage must not resolve the old request."""
    with tempfile.TemporaryDirectory(prefix=f"eid103-native-{sector}-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {"/work/start": b"seed"}, ["/system"]))
        prod = profile(args, "guest-native-broker-fs")
        old = "0" * 32

        def stage(s):
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command('fs.begin(); fs.write("start","same bytes"); fs.seal()', PROMPT)
            s.command(":quit", TOP, b"DRAFT_READY")

        def check_receipt(s, token, marker, state, ident=5):
            out = s.command(f"receipt {ident}@{token}", TOP, marker)
            require(f"state={state}".encode() in out and f"lineage={token}".encode() in out,
                    f"incorrect receipt outcome: {out!r}")

        with boot(prod, code, variables, root/"old", disk, sector, "lineage-old") as s:
            s.command("lineage", TOP, f"EIDOLON_NATIVE_FS_LINEAGE lineage={old}".encode())
            for malformed in ("5@", "5@1", "5@" + "f" * 33, "5@" + "g" * 32, "9007199254740992"):
                s.command(f"receipt {malformed}", TOP, b"EIDOLON_NATIVE_FS_LINEAGE_INVALID")
            stage(s)
            s.command(f"commit 5@{old}", TOP, b"PUBLISHED generation=0002")
            check_receipt(s, old, b"EIDOLON_NATIVE_FS_RECEIPT", "committed")

        lose_newest_root(disk)

        with boot(prod, code, variables, root/"recover", disk, sector, "lineage-recover") as s:
            check_receipt(s, old, b"EIDOLON_NATIVE_FS_UNRESOLVED", "unknown")
            out = s.command("lineage", TOP, b"EIDOLON_NATIVE_FS_LINEAGE lineage=")
            match = re.search(rb"EIDOLON_NATIVE_FS_LINEAGE lineage=([0-9a-f]{32}) since=0+\r?\n", out)
            require(match and match[1].decode() != old, f"no new pending lineage: {out!r}")
            new = match[1].decode()
            s.command("receipt 5", TOP, b"EIDOLON_NATIVE_FS_LINEAGE_REQUIRED")
            stage(s)
            s.command("commit 5", TOP, b"EIDOLON_NATIVE_FS_LINEAGE_REQUIRED")
            out = s.command(f"commit 5@{old}", TOP, b"EIDOLON_NATIVE_FS_LINEAGE_STALE")
            require(f"current_lineage={new}".encode() in out and b"state=unknown" in out,
                    f"old commit did not fence: {out!r}")
            s.command("generation", TOP, b"generation 0001")
            s.command(f"commit 5@{new}", TOP, b"PUBLISHED generation=0002")
            check_receipt(s, old, b"EIDOLON_NATIVE_FS_UNRESOLVED", "unknown")
            check_receipt(s, new, b"EIDOLON_NATIVE_FS_RECEIPT", "committed")
            stage(s)
            s.command("commit", TOP, b"PUBLISHED generation=0003 id=0000000000000006")

        for index in range(2):
            with boot(prod, code, variables, root/f"cold-{index}", disk, sector, "lineage-cold") as s:
                check_receipt(s, old, b"EIDOLON_NATIVE_FS_UNRESOLVED", "unknown")
                check_receipt(s, new, b"EIDOLON_NATIVE_FS_RECEIPT", "committed")
                check_receipt(s, new, b"EIDOLON_NATIVE_FS_RECEIPT", "committed", 6)
        with disk.open("rb") as f:
            report = evaluate(f)
            newest = next(b for b in report["banks"] if b["valid"] and b["generation"] == report["selected"])
            require(newest.get("lineage") == new and newest.get("lineage_since") == 2,
                    f"disk does not record first publication of the new lineage: {newest!r}")
        print(f"M103 native lineage {sector}: identical ID and bytes isolated through recovery and two cold boots PASS", flush=True)



def backing(args, code, variables, sector):
    """Observe reservation and teardown while both service slots matter."""
    def events(out):
        return [(kind,int(owner,16),int(pages)) for kind,owner,pages in re.findall(
            rb"EIDOLON_BROKER_FRAMES_(TAKE|RETURN) owner=([0-9a-f]{16}) pages=(\d+)",out)]

    def owner(out):
        rows=re.findall(rb"owner ([0-9a-f]{16}) broker owned=(\d+) quarantined=(\d+) "
                        rb"dirty=(\d+) dma=(\d+) loaned=(\d+)",out)
        require(len(rows)==1 and rows[0][1:]==(b"8",b"0",b"0",b"0",b"0"),
                f"expected one broker with six data, one RX and one table frame: {out!r}")
        info=re.search(rb"frames total=(\d+) runs=\d+ free=(\d+) owned=(\d+) "
                       rb"quarantined=(\d+) dirty=(\d+)",out)
        require(info is not None, f"frame summary missing: {out!r}")
        return int(rows[0][0],16),info.groups()

    with tempfile.TemporaryDirectory(prefix="eid-broker-backing-") as tmp:
        root=Path(tmp)
        disk=root/"disk.raw"
        baseline=build_image(192,{"/work/start":b"base"},["/system"])
        disk.write_bytes(baseline)
        live=profile(args,"guest-native-broker-fs-test")
        prod=profile(args,"guest-native-broker-fs")
        with boot(live,code,variables,root/"live",disk,sector,f"broker-backing-{sector}") as s:
            current,counts=owner(s.command("memory",TOP))
            require(events(s.log)==[(b"TAKE",current,8)],"unexpected initial broker backing")
            issued=current
            for _ in range(3):
                out=s.command("fs-broker-test-bad",TOP,b"EIDOLON_BROKER_REJECT kept")
                got=events(out)
                require(len(got)==2 and got[0][0]==b"TAKE" and got[0][1]>issued and
                        got[0][2]==8 and got[1]==(b"RETURN",got[0][1],8),
                        f"rejected probe must retire only its fresh candidate: {out!r}")
                issued=got[0][1]
                require(owner(s.command("memory",TOP))==(current,counts),
                        "rejected probe changed the live slot or lost frames")
                # The original service still handles read requests after rejection.
                s.command("eid",PROMPT,b"SOURCE CPL3")
                s.command('print(fs.read("start"))',PROMPT,b"base\r\n")
                s.command(":quit",TOP)
                out=s.command("fs-broker-test-good",TOP,b"EIDOLON_BROKER_SWITCH image=02")
                got=events(out)
                require(len(got)==2 and got[0][0]==b"TAKE" and got[0][1]>issued and
                        got[0][2]==8 and got[1]==(b"RETURN",current,8),
                        f"candidate must start before former live slot retires: {out!r}")
                issued=current=got[0][1]
                require(owner(s.command("memory",TOP))==(current,counts),
                        "successful replacement lost frames or retained old slot")
        require(disk.read_bytes()==baseline,"read-only swaps changed the volume")
        with boot(prod,code,variables,root/"cold",disk,sector,f"broker-backing-cold-{sector}") as s:
            s.command("fs-broker-test-bad",TOP,b"unknown command")
            owner(s.command("memory",TOP))
        require(disk.read_bytes()==baseline,"cold startup altered the volume")
    print(f"Native broker frames {sector}: RX and leaf lease with each slot; rejected and live swaps scrub the right owner PASS",flush=True)

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--machine",default="q35")
    parser.add_argument("--build-dir",type=Path,required=True)
    parser.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=parser.parse_args()
    code,variables=firmware()
    with ThreadPoolExecutor(2) as pool:
        for job in [pool.submit(run,args,code,variables,sector) for run in (exercise,fence,ingress,rollover,lineage_recovery,backing) for sector in (512,4096)]:
            job.result()
