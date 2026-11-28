#!/usr/bin/env python3
"""Prove the named default and direct fallback are distinct and interoperate."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROMPT = b"luau> "


def test(args, code, variables, sector):
    prof = lambda selector: argparse.Namespace(**vars(args), selector=selector)
    with tempfile.TemporaryDirectory(prefix="eid94-") as tmp:
        root = Path(tmp)
        volume = root / "disk.raw"
        volume.write_bytes(build_image(192,{"/work/start":b"seed"},["/system"]))
        with boot(prof("guest-native-source"),code,variables,root/"default",volume,sector,f"m94-{sector}-default") as s:
            require(b"STORAGE brokered receipts=rolling-64" in s.log and
                    b"EIDOLON_BROKER_ENDPOINT_READY" in s.log,"default did not bind the broker")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('fs.begin(); fs.write("start","promoted"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("commit 17",TOP,b"PUBLISHED generation=0002 id=0000000000000011")
            s.command("receipt 17",TOP,b"EIDOLON_NATIVE_FS_RECEIPT")
        before=volume.read_bytes()
        with boot(prof("guest-native-direct"),code,variables,root/"fallback",volume,sector,f"m94-{sector}-fallback") as s:
            require(b"STORAGE direct no-broker-receipts" in s.log and
                    b"EIDOLON_BROKER_ENDPOINT_READY" not in s.log,"fallback was not direct")
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('print(fs.read("start"))',PROMPT,b"promoted\r\n")
            s.command(":quit",TOP,b"no sealed draft")
            s.command("receipt 17",TOP,b"unknown command")
        require(volume.read_bytes()==before,"diagnostic fallback read changed volume")
        with boot(prof("guest-native-source"),code,variables,root/"return",volume,sector,f"m94-{sector}-return") as s:
            s.command("commit 17",TOP,b"EIDOLON_NATIVE_FS_RECEIPT id=0000000000000011 generation=0002")
            s.command("generation",TOP,b"generation 0002")
        require(volume.read_bytes()==before,"returning to default reapplied committed operation")
        # Prove the explicitly chosen direct image still has its old
        # behavior on a separate volume, rather than silently forwarding.
        legacy=root/"direct.raw"
        legacy.write_bytes(build_image(192,{"/work/start":b"legacy"}))
        with boot(prof("guest-native-direct"),code,variables,root/"direct",legacy,sector,f"m94-{sector}-direct") as s:
            s.command("eid",PROMPT,b"SOURCE CPL3")
            s.command('fs.begin(); fs.write("start","direct"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            out=s.command("commit",TOP,b"PUBLISHED generation=0002")
            require(b" id=" not in out,"direct fallback invented a receipt")
        print(f"M94 {sector}: brokered native default, explicit direct fallback, cold return preserves receipt PASS",flush=True)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    args=p.parse_args()
    code,variables=firmware()
    with ThreadPoolExecutor(2) as workers:
        for case in [workers.submit(test,args,code,variables,w) for w in (512,4096)]:
            case.result()
