#!/usr/bin/env python3
"""Q35 checked package activation against the unpublished catalog."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_packages import PROMPT, current, inbox
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import export
from mkefs import build_image


def exercise(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid43-{logical}-") as d:
        root=Path(d)
        image=root/"fs.raw"
        v1={"main.luau":b"return {version=1, double=function(x) return x*2 end}\n"}
        # Direct import works. The existing consumer calls an export no longer present.
        bad={"main.luau":b'require=function() return {run=function() return 42 end} end\n'
                        b'return {version=2, twice=function(x) return x*2 end}\n'}
        v3={"main.luau":b'return {version=3, trial=fs==nil, double=function(x) return x*2 end}\n'}
        timer={"main.luau":b'pcall(function() while true do end end); return {}\n'}
        syntax={"main.luau":b'local =\n'}
        consumer={"main.luau":b'return {run=function() return require("mathlib").double(21) end}\n'}
        seed=inbox("1",consumer,name="consumer")
        for version,files in (("1",v1),("2",bad),("3",v3),("loop",timer),("syntax",syntax)):
            seed.update(inbox(version,files))
        if args.native:
            caught_oom = b'local ok,e=pcall(function() return string.rep("a",5*1024*1024) end); ' \
                b'assert(not ok and string.find(e,"memory")); return {}\n'
            seed.update(inbox("oom",{"main.luau":caught_oom}))
        image.write_bytes(build_image(224,seed,["/work"],recycle_pins=True))
        profile=b"native-v2" if args.native else b"compat-v2"
        prefix=f"m43-{logical}-"+profile.decode()+("-cut" if args.power_cut else "")
        check='require("consumer").run()==42'
        def active(s, version):
            s.command("eid",PROMPT)
            s.command(f'assert(require("mathlib").version=={version}); print({check})',PROMPT,b"true\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        def refused(s, command, marker):
            before=image.read_bytes()
            out=s.command(command,TOP,b"EIDOLON_PKG_REFUSED health")
            require(b"EIDOLON_PKG_HEALTH_FAIL profile="+profile+b"\r\n" in out and marker in out and
                    b"EIDOLON_PKG_HEALTH_PASS" not in out,repr(out))
            require(image.read_bytes()==before,"a rejected check wrote persistent bytes")
        with boot(args,code,variables,root/"reject",image,logical,prefix+"-reject") as s:
            s.command("pkg runtime",TOP,b"EIDOLON_PKG_RUNTIME profile="+profile)
            ok=s.command("install-checked mathlib 1",TOP,b"EIDOLON_PKG_INSTALLED mathlib 1 generation=0002")
            require(b"EIDOLON_PKG_HEALTH_PASS profile="+profile+b"\r\n" in ok,"health result lost profile")
            s.command("install-checked consumer 1 "+check,TOP,b"EIDOLON_PKG_INSTALLED consumer 1 generation=0003")
            refused(s,"install-checked mathlib 2 "+check,b"attempt to call a nil value")
            refused(s,"install-checked mathlib loop",b"execution deadline exceeded")
            refused(s,"install-checked mathlib syntax",b"Expected")
            if args.native:
                refused(s,"install-checked mathlib oom",b"allocation failed")
            refused(s,"install-checked mathlib 3 42",b"check did not return true")
            refused(s,"install-checked mathlib 3 false",b"check did not return true")
            active(s,1)
        require(current(image)[0]==3,"failed health check changed selected generation")
        with boot(args,code,variables,root/"cold-before",image,logical,prefix+"-cold-before") as s:
            active(s,1)
            if args.power_cut:
                out=s.command("install-checked-cut mathlib 3 "+check,b"EIDOLON_PKG_CUT pre-publication")
                require(b"EIDOLON_PKG_HEALTH_PASS" in out,"cut was not after a passed check")
                s.vm.kill()
                s.vm.wait(timeout=5)
        generation, files=current(image)
        require(generation==3 and "/pkg/mathlib/3/main.luau" not in files and
                "/pkg/mathlib/2/main.luau" not in files,"unpublished version reached selected tree")
        with boot(args,code,variables,root/"publish",image,logical,prefix+"-publish") as s:
            active(s,1)
            # The ordinary runner has fs available; the health runner must not.
            trial='fs==nil and require("mathlib").version==3 and require("mathlib").trial and '+check
            s.command("install-checked mathlib 3 "+trial,TOP,b"EIDOLON_PKG_INSTALLED mathlib 3 generation=0004")
            active(s,3)
            refused(s,"activate-checked mathlib 1 false",b"check did not return true")
            s.command("activate-checked mathlib 1 "+check,TOP,b"EIDOLON_PKG_ACTIVATED mathlib 1 generation=0005")
            active(s,1)
            s.command("activate-checked mathlib 3 "+trial,TOP,b"EIDOLON_PKG_ACTIVATED mathlib 3 generation=0006")
            before=image.read_bytes()
            s.command("activate-checked mathlib 3 "+trial,TOP,b"EIDOLON_PKG_ACTIVATED mathlib 3 generation=0006")
            require(image.read_bytes()==before,"checked no-op activation wrote disk")
        with boot(args,code,variables,root/"cold-after",image,logical,prefix+"-cold-after") as s:
            active(s,3)
        gen,files=current(image)
        expected=b"EIDCAT1\n"+b"".join(
            f"{name} {version} ".encode()+hashlib.sha256(manifest(name,version,"main.luau",payload)).hexdigest().encode()+b"\n"
            for name,version,payload in (("consumer","1",consumer),("mathlib","3",v3)))
        with image.open("rb") as f:
            export(f,files["/pkg/.catalog"],root/"catalog")
        require(gen==6 and (root/"catalog").read_bytes()==expected,"unexpected published catalog")
        cut=", killed after check before publication" if args.power_cut else ""
        print(f"Q35 package health {logical} ({profile.decode()}): isolated proposed catalog, incompatible consumer, deadline, checked rollback and cold recovery{cut} PASS",flush=True)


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
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-luau"
    code,variables=firmware()
    widths=[args.only] if args.only else [512,4096]
    with ThreadPoolExecutor(max_workers=2) as pool:
        for j in [pool.submit(exercise,args,code,variables,w) for w in widths]:
            j.result()


if __name__=="__main__":
    main()
