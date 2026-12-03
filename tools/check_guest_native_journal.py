#!/usr/bin/env python3
"""Exercise native Luau receipts across broker process failure and cold boot."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
from pathlib import Path
import struct
import tempfile

from check_boot import firmware
from check_guest_broker_files import row
from check_guest_broker_multi import scope0
from check_guest_packages import current
from check_guest_worker import TOP, boot, lose_newest_root
from check_trial import require
from inspect_efs import export
from mkefs import build_image

PROMPT = b"luau> "
PATH = "/work/a/journal"
RECEIPTS = "/system/broker-receipts-a"


def test(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid90-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {PATH: b"A:"}, ["/system"]))
        fault = argparse.Namespace(**vars(args), selector="guest-native-journal-test")
        prod = argparse.Namespace(**vars(args), selector="guest-native-journal")
        with boot(fault, code, variables, root / "live", disk, sector, f"m90-{sector}-live") as s:
            s.command("journal-cut-after", TOP, b"armed after publication")
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command('print(journal.scope(), journal.query(7))', PROMPT, b"nil\trefused\tnil")
            s.command('print(journal.fresh())', PROMPT, b"ok\t" + scope0().encode())
            s.command('state={value=739}; _,h=journal.open("journal"); print(journal.read(h))', PROMPT, b"ok\tA:\r\n")
            out = s.command('print(journal.append(h,7,"alpha"))', PROMPT, b"retry\tnil")
            require(b"EIDOLON_BROKER_COMMITTED_REPLY_LOST" in out and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out and
                    b"EIDOLON_BROKER_FRAMES_RETURN owner=8000000000000003 pages=8" in out,
                    "broker was not replaced and its old pages returned")
            s.command("print(state.value,journal.query(7))", PROMPT, b"739\tok\t7\r\n")
            s.command("print(journal.read(h))", PROMPT, b"stale\tnil")
            s.command('_,h=journal.open("journal"); print(journal.append(h,7,"alpha"))', PROMPT, b"ok\t7\r\n")
            s.command('print(journal.append(h,7,"other"))', PROMPT, b"conflict\tnil")
            s.command('print(journal.read(h,2))', PROMPT, b"ok\talpha\r\n")
            s.command(':quit', TOP, b"EIDOLON_BACKING_RELEASE")
            s.command("generation", TOP, b"generation 0002")
            s.command("journal-cut-before", TOP, b"armed before publication")
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command(f'print(journal.resume("{scope0()}"))', PROMPT, b"ok\r\n")
            s.command('state=841; _,h=journal.open("journal")', PROMPT)
            out = s.command('print(journal.append(h,8,"beta"))', PROMPT, b"retry\tnil")
            require(b"EIDOLON_BROKER_DRAFT_DISCARDED" in out and
                    b"EIDOLON_BROKER_SWITCH image=01 epoch=0003" in out, "unpublished draft survived")
            s.command("print(state,journal.query(8))", PROMPT, b"841\tabsent\tnil")
            s.command('_,h=journal.open("journal"); print(journal.append(h,8,"beta"))', PROMPT, b"ok\t11\r\n")
            s.command(":quit", TOP, b"EIDOLON_BACKING_RELEASE")
        print(f"M90 {sector}: before/after publication replacement, same VM, stale handle, and retry checked", flush=True)
        generation, files = current(disk)
        require(generation == 3, "unexpected number of filesystem publications")
        receipt = b"EIDBFS4\0" + row(7, PATH, b"alpha", 7) + struct.pack("<Q", 1) + bytes(16)
        receipt += row(8, PATH, b"beta", 11) + struct.pack("<Q", 1) + bytes(16)
        with disk.open("rb") as f:
            for i, (name, expected) in enumerate(((PATH,b"A:alphabeta"), (RECEIPTS,receipt))):
                dest = root / f"export-{i}"
                export(f, files[name], dest)
                require(dest.read_bytes() == expected, "independent export mismatch: " + name)
        baseline = disk.read_bytes()
        with boot(prod, code, variables, root / "cold", disk, sector, f"m90-{sector}-cold") as s:
            s.command("journal-cut-after", TOP, b"unknown command")
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command(f'print(journal.resume("{scope0()}"), journal.scope())', PROMPT, b"ok\t" + scope0().encode())
            s.command("print(journal.query(7))", PROMPT, b"ok\t7\r\n")
            s.command('_,h=journal.open("journal"); print(journal.read(h))', PROMPT, b"ok\tA:alphabeta\r\n")
            s.command('print(journal.append(h,8,"beta"))', PROMPT, b"ok\t11\r\n")
            s.command('print(journal.append(h,8,"other"))', PROMPT, b"conflict\tnil")
            s.command('print(pcall(fs.begin))', PROMPT, b"false")
            s.command(":quit", TOP, b"EIDOLON_BACKING_RELEASE")
        require(disk.read_bytes() == baseline, "cold replay wrote to disk")
        print(f"M90 {sector}: exact payload and receipt audited; production cold replay unchanged PASS", flush=True)


def fence(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid90-fence-") as tmp:
        root = Path(tmp)
        disk = root / "disk.raw"
        disk.write_bytes(build_image(192, {PATH: b"A:"}, ["/system"]))
        fixture = argparse.Namespace(**vars(args), selector="guest-native-journal-fence")
        with boot(fixture, code, variables, root / "live", disk, sector, f"m90-{sector}-fence") as s:
            s.command("eid", PROMPT, b"SOURCE CPL3")
            s.command('print(journal.fresh())', PROMPT, b"ok\t" + scope0().encode())
            s.command('state=617; _,h=journal.open("journal")', PROMPT)
            out = s.command('print(journal.append(h,9,"delta"))', PROMPT, b"retry\tnil")
            require(b"publication-ack-lost" in out and b"PUBLICATION_UNKNOWN" in out,
                    "publication fault not reached")
            out = s.command("print(journal.query(9))", PROMPT, b"storage\tnil")
            require(b"recovery-flush-failed" in out and b"EIDOLON_BROKER_SWITCH" not in out,
                    "broker exposed an uncertain receipt")
            out = s.command("print(state,journal.query(9))", PROMPT, b"617\tok\t7")
            require(b"EIDOLON_BROKER_SWITCH image=01 epoch=0002" in out,
                    "receipt was resolved without a fresh broker probe")
            s.command("print(journal.read(h))", PROMPT, b"stale\tnil")
            s.command('_,h=journal.open("journal"); print(journal.append(h,9,"delta"))', PROMPT, b"ok\t7")
            s.command('print(journal.read(h))', PROMPT, b"ok\tA:delta")
            s.command(":quit", TOP, b"EIDOLON_BACKING_RELEASE")
        require(current(disk)[0] == 2, "uncertain publication applied twice")
        print(f"M90 {sector}: native receipt withheld until recovery fence and broker reprobe PASS", flush=True)


def lineage_recovery(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid103-journal-") as d:
        root=Path(d)
        disk=root/"disk.raw"
        disk.write_bytes(build_image(192,{PATH:b"A:"},["/system"]))
        prod=argparse.Namespace(**vars(args),selector="guest-native-journal")
        old=scope0()
        def open_journal(s):
            s.command('_,h=journal.open("journal"); assert(h)',PROMPT)
        def resume(s, token):
            s.command(f'print(journal.resume("{token}"),journal.scope())',PROMPT,b"ok\t"+token.encode())
        with boot(prod,code,variables,root/"old",disk,sector,"journal-lineage-old") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command("print(journal.fresh())",PROMPT,b"ok\t"+old.encode())
            open_journal(s)
            s.command('print(journal.append(h,6,"first"))',PROMPT,b"ok\t7")
            s.command('print(journal.append(h,7,"same"))',PROMPT,b"ok\t11")
            s.command(":quit",TOP,b"EIDOLON_BACKING_RELEASE")
        require(lose_newest_root(disk)==3,"wrong journal publication damaged")
        with boot(prod,code,variables,root/"recover",disk,sector,"journal-lineage-recover") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command("print(journal.scope(),journal.query(7))",PROMPT,b"nil\trefused\tnil")
            resume(s,old)
            s.command("print(journal.query(6))",PROMPT,b"ok\t7")
            s.command("print(journal.query(7))",PROMPT,b"resync\tnil")
            open_journal(s)
            s.command('print(journal.append(h,7,"same"))',PROMPT,b"resync\tnil")
            out=s.command("print(journal.fresh())",PROMPT,b"ok\t")
            found=re.search(rb"ok\t([0-9a-f]{32}\.[0-9a-f]{16})",out)
            require(found and found[1].decode()!=old,"fresh journal scope did not rotate")
            fresh=found[1].decode()
            open_journal(s)
            s.command('print(journal.append(h,7,"same"))',PROMPT,b"ok\t11")
            s.command(":quit",TOP,b"EIDOLON_BACKING_RELEASE")
        before=disk.read_bytes()
        with boot(prod,code,variables,root/"cold",disk,sector,"journal-lineage-cold") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            resume(s,old)
            s.command("print(journal.query(7))",PROMPT,b"resync\tnil")
            resume(s,fresh)
            s.command("print(journal.query(7))",PROMPT,b"ok\t11")
            s.command(":quit",TOP,b"EIDOLON_BACKING_RELEASE")
        require(disk.read_bytes()==before and current(disk)[0]==3,"journal resolved an old ID by writing")
        print(f"M103 journal scope {sector}: Luau resume preserves history and refuses historical writes PASS",flush=True)


def live_lineage_remount(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid103-live-journal-") as d:
        root=Path(d)
        disk=root/"disk.raw"
        disk.write_bytes(build_image(192,{PATH:b"A:"},["/system"]))
        fixture=argparse.Namespace(**vars(args),selector="guest-native-journal-test")
        with boot(fixture,code,variables,root/"live",disk,sector,"journal-lineage-live") as s:
            s.command("journal-fixture-lose-root",TOP,b"armed remount")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command("state=319; print(journal.fresh())",PROMPT,b"ok\t"+scope0().encode())
            s.command('_,h=journal.open("journal"); print(journal.append(h,6,"first"))',PROMPT,b"ok\t7")
            s.command('print(journal.append(h,7,"same"))',PROMPT,b"ok\t11")
            before=disk.read_bytes()
            out=s.command("print(state,journal.query(7))",PROMPT,b"319\tresync\tnil")
            require(b"lineage-loss-remount" in out and b"EIDOLON_BROKER_SWITCH" in out,
                    "did not remount within the same Luau session")
            s.command("print(journal.scope())",PROMPT,scope0().encode()+b"\r\n")
            s.command("print(journal.query(6))",PROMPT,b"ok\t7")
            s.command('print(journal.append(h,7,"same"))',PROMPT,b"resync\tnil")
            s.command('_,h=journal.open("journal"); print(journal.append(h,7,"same"))',PROMPT,b"resync\tnil")
            s.command(":quit",TOP,b"EIDOLON_BACKING_RELEASE")
        require(disk.read_bytes()==before,"a downgraded session wrote to the disk")
        print(f"M103 live journal {sector}: remount keeps the session and downgrades its scope to query-only PASS",flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--machine", default="q35")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    args = parser.parse_args()
    code, variables = firmware()
    with ThreadPoolExecutor(2) as pool:
        jobs = [pool.submit(case,args,code,variables,sector)
                for case in (test,fence,lineage_recovery,live_lineage_remount) for sector in (512,4096)]
        for job in jobs:
            job.result()
