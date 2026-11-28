#!/usr/bin/env python3
"""Prove package sharing and atomic index/catalog publication on native NVMe."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import struct
import tempfile

from check_boot import firmware
from check_guest_packages import PROMPT, current, inbox
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import export
from mkefs import build_image

POOL=b"EIDPOOL1\nchunker whole-v1\nhash sha256\n"
CAT="/pkg/.catalog"


def obj(payload):
    return "/obj/"+hashlib.sha256(payload).hexdigest()


def encoded(payload):
    return b"EIDOBJ1\0"+struct.pack("<Q",len(payload))+payload


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid47-{logical}-") as tmp:
        root=Path(tmp)
        image=root/"state.raw"
        shared=b'return {answer=47}\n--'+b'q'*9000
        first=b'first notes\n'
        second=b'second notes\n'
        v1={"main.luau":shared,"notes":first}
        v2={"main.luau":shared,"notes":second}
        seed=inbox("1",v1,name="shared")
        seed.update(inbox("2",v2,name="shared"))
        seed.update(inbox("bad",{"main.luau":b"invalid hash"},v2,name="shared"))
        image.write_bytes(build_image(240,seed,["/work","/system"]))
        label=f"m47-{logical}"+("-cut" if args.power_cut else "")
        def active(s):
            s.command("eid",PROMPT,b"EIDOLON_NATIVE_LUAU SOURCE" if args.native else b"EIDOLON_LUAU_READY")
            s.command('print(require("shared").answer)',PROMPT,b"47\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        def snapshot(wanted, keep):
            gen,files=current(image)
            require(gen==wanted,"unexpected generation: "+str(gen))
            present={p for p in files if p.startswith("/obj/") and p!="/obj/.pool"}
            require(present=={obj(x) for x in ([shared,first]+([second] if wanted>=3 else []))},
                    f"expected one entry per decoded ID, got {present}")
            paths={f"/pkg/shared/{v}/manifest" for v in keep}
            require({p for p in files if p.startswith("/pkg/shared/") and p.endswith("/manifest")}==paths,
                    "unexpected visible version manifests")
            require(not any(p.startswith("/pkg/shared/") and p.endswith(("/main.luau","/notes")) for p in files),
                    "duplicate file in installed version tree")
            expected={"/obj/.pool":POOL}
            for v in keep:
                expected[f"/pkg/shared/{v}/manifest"]=manifest("shared",v,"main.luau",v1 if v=="1" else v2)
            selected="1" if wanted in (2,4) else "2"
            digest=hashlib.sha256(manifest("shared",selected,"main.luau",v1 if selected=="1" else v2)).hexdigest()
            expected[CAT]=f"EIDCAT1\nshared {selected} {digest}\n".encode()
            with image.open("rb") as f:
                for i,(key,data) in enumerate(expected.items()):
                    dest=root/f"out-{wanted}-{i}"
                    export(f,files[key],dest)
                    require(dest.read_bytes()==data,"independent export mismatch: "+key)
                for i,data in enumerate([shared,first]+([second] if wanted>=3 else [])):
                    key=obj(data)
                    dest=root/f"object-{wanted}-{i}"
                    export(f,files[key],dest)
                    stream=dest.read_bytes()
                    require(stream[:8]==b"EIDOBJ1\0" and len(stream)>=16,"invalid raw envelope")
                    decoded=stream[16:]
                    require(struct.unpack_from("<Q",stream,8)[0]==len(decoded) and
                            obj(decoded)==key and decoded==data,"content ID or decoded bytes mismatch")
        with boot(args,code,variables,root/"stage",image,logical,label+"-stage") as s:
            s.command('install-checked shared 1 require("shared").answer==47',TOP,b"EIDOLON_PKG_INSTALLED shared 1 generation=0002")
            active(s)
            s.command("install shared bad",TOP,b"EIDOLON_PKG_REFUSED")
            if args.power_cut:
                s.command('install-checked-cut shared 2 require("shared").answer==47',b"EIDOLON_PKG_CUT pre-publication")
                s.vm.kill()
                s.vm.wait(timeout=5)
        snapshot(2,["1"])
        with boot(args,code,variables,root/"cold-v1",image,logical,label+"-cold-v1") as s:
            active(s)
            s.command('install-checked shared 2 require("shared").answer==47',TOP,b"EIDOLON_PKG_INSTALLED shared 2 generation=0003")
        snapshot(3,["1","2"])
        with boot(args,code,variables,root/"cold-v2",image,logical,label+"-cold-v2") as s:
            active(s)
            s.command("remove shared 2",TOP,b"EIDOLON_PKG_REFUSED active-version")
            s.command('activate-checked shared 1 require("shared").answer==47',TOP,b"EIDOLON_PKG_ACTIVATED shared 1 generation=0004")
            active(s)
            s.command("activate shared 2",TOP,b"EIDOLON_PKG_ACTIVATED shared 2 generation=0005")
            s.command("remove shared 1",TOP,b"EIDOLON_PKG_REMOVED shared 1 generation=0006")
            s.command("activate shared 1",TOP,b"EIDOLON_PKG_REFUSED manifest")
            s.command("install shared 1",TOP,b"EIDOLON_PKG_REFUSED immutable-version")
        snapshot(6,["2"])
        with boot(args,code,variables,root/"cold-survivor",image,logical,label+"-cold-survivor") as s:
            active(s)
        # Supply a logical fixture with a malformed stored object. This is
        # not a golden-disk comparison and uses no physical address in a key.
        bad=root/"bad-obj.raw"
        good_manifest=manifest("shared","1","main.luau",v1)
        digest=hashlib.sha256(good_manifest).hexdigest()
        invalid_length=b"EIDOBJ1\0"+struct.pack("<Q",len(shared)+1)+shared
        bad.write_bytes(build_image(240,{"/obj/.pool":POOL,obj(shared):invalid_length,
                         obj(first):encoded(first),"/pkg/shared/1/manifest":good_manifest,
                         CAT:f"EIDCAT1\nshared 1 {digest}\n".encode()},["/work"]))
        with boot(args,code,variables,root/"malformed",bad,logical,label+"-malformed") as s:
            s.command("eid",PROMPT)
            s.command('local ok,e=pcall(require,"shared"); assert(not ok); print(e)',PROMPT,b"FORMAT")
            s.command(":quit",TOP,b"no sealed draft")
        cut=", pre-publication QEMU kill" if args.power_cut else ""
        print(f"Q35 raw package objects {logical}: one shared payload, cold boot for both versions, rollback, removal, exact logical exports{cut} PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    p.add_argument("--power-cut",action="store_true")
    p.add_argument("--native",action="store_true",help="test the native Luau profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT=b"luau> "
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-objects"
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,code,variables,w) for w in ([args.only] if args.only else [512,4096])]:
            job.result()


if __name__=="__main__":
    main()
