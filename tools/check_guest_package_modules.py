#!/usr/bin/env python3
"""Check package-local imports on both Q35 NVMe sector sizes."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import tempfile

from check_boot import firmware
from check_guest_packages import PROMPT, current, inbox
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


def exercise(args, code, variables, logical):
    v=lambda n: {
        "main.luau": b'assert(fs==nil); local h=require("./helper.luau"); assert(h==require("./helper.luau")); return h\n',
        "helper.luau": (
            b'assert(fs==nil); private_marker=true\n'
            b'return {answer=require("./base.luau"), private=private_marker, read=function(cap) return cap("marker") end}\n'
        ),
        "base.luau": f"assert(private_marker==nil); return {n}\n".encode()+b"--"+b"x"*5000,
    }
    extended=v(51)
    extended["main.luau"]=(
        b'for _, p in ipairs({"./empty.luau","./space.luau","./comment.luau","./nil.luau"}) do\n'
        b'    assert(require(p)==true and require(p)==true, p)\n'
        b'end\n'
    )+extended["main.luau"]
    extended.update({
        "empty.luau": b"",
        "space.luau": b" \t\n",
        "comment.luau": b"-- no result\n",
        "nil.luau": b"return nil\n",
    })
    fixtures=inbox("1",extended,name="alpha")
    fixtures.update(inbox("2",v(52),name="alpha"))
    fixtures.update(inbox("1",v(95),name="beta"))
    bad=v(0)
    bad["base.luau"]=b'return require("./helper.luau")'
    fixtures.update(inbox("3",bad,name="alpha"))
    missing=v(0)
    missing["base.luau"]=b'return require("./unlisted.luau")'
    fixtures.update(inbox("4",missing,name="alpha"))
    fixtures["/work/inbox/alpha/4/unlisted.luau"]=b"return 999"
    fixtures.update(inbox("5",{**v(0),"base.luau":b'return require("./main.luau")'},name="alpha"))
    fixtures.update(inbox("6",{**v(0),"base.luau":b'return require("./../work.luau")'},name="alpha"))
    fixtures.update(inbox("7",{**v(0),"base.luau":b'return 99'},v(0),name="alpha"))
    with tempfile.TemporaryDirectory(prefix="eid51-") as tmp:
        root=Path(tmp)
        image=root/"state.raw"
        fixtures["/work/marker"]=b"explicit"
        image.write_bytes(build_image(512,fixtures))
        profile="native" if args.native else "compatibility"
        label=f"m51-{logical}-{profile}"
        def use(s,a):
            s.command("eid",PROMPT)
            s.command(f'assert(require("alpha").private); print(require("alpha").answer,require("beta").answer)',
                      PROMPT,f"{a}\t95\r\n".encode())
            s.command('print(require("alpha").read(fs.read))',PROMPT,b"explicit\r\n")
            s.command('local ok,e=pcall(require,"./helper.luau"); assert(not ok); print(e)',PROMPT,b"inside a package")
            s.command('local ok,e=pcall(require,"alpha/base.luau"); assert(not ok); print(e)',PROMPT,b"package name")
            s.command(":quit",TOP,b"no sealed draft")
        with boot(args,code,variables,root/"install",image,logical,label+"-install") as s:
            s.command('install-checked alpha 1 require("alpha").answer==51',TOP,b"INSTALLED alpha 1 generation=0002")
            s.command('install-checked beta 1 require("beta").answer==95',TOP,b"INSTALLED beta 1 generation=0003")
            use(s,51)
            for version, err in [(3,b"cyclic import"),(4,b"MISSING"),(5,b"DENIED"),(6,b"inside a package")]:
                out=s.command(f"install-checked alpha {version}",TOP,b"EIDOLON_PKG_REFUSED health")
                require(err in out,"unexpected failure: "+repr(out))
            s.command("install-checked alpha 7",TOP,b"EIDOLON_PKG_REFUSED payload-hash")
            s.command("generation",TOP,b"generation 0003")
            s.command('install-checked alpha 2 require("alpha").answer==52',TOP,b"INSTALLED alpha 2 generation=0004")
            use(s,52)
        gen, index=current(image)
        require(gen==4 and not any(f"/pkg/alpha/{i}/manifest" in index for i in range(3,8)),
                "a failed install became visible")
        with boot(args,code,variables,root/"cold",image,logical,label+"-cold") as s:
            use(s,52)
            s.command('activate-checked alpha 1 require("alpha").answer==51',TOP,b"ACTIVATED alpha 1 generation=0005")
            use(s,51)
        with boot(args,code,variables,root/"rollback-cold",image,logical,label+"-rollback-cold") as s:
            use(s,51)
            s.command("install alpha 4",TOP,b"INSTALLED alpha 4 generation=0006")
            s.command("eid",PROMPT)
            s.command('for i=1,2 do local ok,e=pcall(require,"alpha"); assert(not ok and string.find(e,"MISSING",1,true)); print("retry missing") end',
                      PROMPT,b"retry missing\r\nretry missing\r\n")
            s.command('print(require("beta").answer)',PROMPT,b"95\r\n")
            s.command(":quit",TOP,b"no sealed draft")
        print(f"Q35 {profile} package modules {logical}: explicit filesystem argument, no ambient fs, empty/space/comment/nil helpers, nested imports,"
              " per-package cache, version switch, cold rollback,"
              " cyclic/unlisted/traversal/entry-alias digest refusal and repeated failure cleanup PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--native",action="store_true",help="test the native Luau profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT=b"luau> "
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-recode"
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for task in [pool.submit(exercise,args,code,variables,w) for w in (512,4096)]:
            task.result()


if __name__=="__main__":
    main()
