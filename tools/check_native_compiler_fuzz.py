#!/usr/bin/env python3
"""Bounded differential test of ordinary Luau language behavior, not raw bytecode."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import random
import subprocess
import tempfile

from check_boot import firmware
from check_guest_native_source import PROMPT, READY
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image


@dataclass(frozen=True)
class Case:
    src: str
    kind: str
    expected: str | None = None
    leaf: str | None = None


def corpus(seed, count):
    rng=random.Random(seed)
    cases=[]
    for i in range(count):
        a,b,c=(rng.randint(0,97) for _ in range(3))
        n=rng.randint(1,12)
        swap=rng.randint(1,3)
        kind=i%12
        if kind==0:
            cases.append(Case(f"local x: number={a}; x+={b}; return x*{c}","ok",str((a+b)*c)))
        elif kind==1:
            cases.append(Case(f"local x={a}; local function f(y) x+=y; return x end; local z=f({b}); return z+f({c})","ok",str(2*(a+b)+c)))
        elif kind==2:
            cases.append(Case(f"local x=0; for i=1,{n} do if i%{swap+1}==0 then continue end; x+=i end; return x",
                              "ok",str(sum(j for j in range(1,n+1) if j%(swap+1)))))
        elif kind==3:
            cases.append(Case(f"local t={{{a},{b},{c}}}; t[{swap}]+={n}; return t[1]+t[2]+t[3]","ok",str(a+b+c+n)))
        elif kind==4:
            cases.append(Case(f"return string.format('%04d:%d', {a}*{b}, #{{1,2,3}})","ok",f"{a*b:04d}:3"))
        elif kind==5:
            cases.append(Case(f"local t={{a={a},b={b}}}; return if t.a<t.b then t.b else t.a","ok",str(max(a,b))))
        elif kind==6:
            cases.append(Case(f"return 0x{a:x} + 0b{b:b} + {c+1000:_}","ok",str(a+b+c+1000)))
        elif kind==7:
            cases.append(Case(f"local x: number = ; return {a}", "compile"))
        elif kind==8:
            cases.append(Case(f"return ('missing quote {a})","compile"))
        elif kind==9:
            cases.append(Case(f"if {a} > {b} then return {c}", "compile"))
        elif kind==10:
            cases.append(Case(f"repeat if flag then continue end; local n={a}; until n>{b}", "compile"))
        else:
            cases.append(Case(f"error('ordinary runtime error {a}-{b}-{c}')", "runtime"))
    # Exercise the serial and stored-source routes separately.
    cases.extend([
        Case("return tonumber('0b101',2) or -1","ok","5"),
        Case("return tonumber('0B111',2) or -1","ok","7"),
        Case("return tonumber('0b101',16) or -1","ok",str(0xb101)),
        Case("return tonumber('  +0b101',2) or -1","ok","5"),
        Case("return tonumber('0b',2) or -1","ok","-1"),
        Case("return tonumber('0b102',2) or -1","ok","-1"),
        Case("return tonumber('0b0001 ',2) or -1","ok","1"),
        Case("return tonumber('0B101',10) or -1","ok","-1"),
        Case("local x=12;\n--"+"p"*65510+"\nreturn 42","ok","42","large-ok.luau"),
        Case("--"+"p"*65514+"\nlocal broken =","compile",None,"large-bad.luau"),
    ])
    return cases


def host_outputs(exe,cases):
    stream=b"".join(str(len(raw)).encode()+b"\n"+raw for raw in
                    (case.src.encode() for case in cases))
    proc=subprocess.run([str(exe.resolve())],input=stream,capture_output=True,check=True,timeout=60)
    rows=proc.stdout.splitlines()
    require(len(rows)==len(cases),"host oracle output count mismatch")
    out=[]
    for i,(row,case) in enumerate(zip(rows,cases)):
        kind,_,hexed=row.partition(b" ")
        text=bytes.fromhex(hexed.decode()).decode()
        require(kind.decode()==case.kind,f"case {i} ({case.leaf or 'serial'}): expected {case.kind}, host gave {kind.decode()}: {text[:120]!r}")
        if case.expected is not None:
            require(text==case.expected,f"case {i}: host disagreed with independent value: {text!r}")
        out.append((kind.decode(),text))
    return out


def outcome(msg):
    text=msg.removesuffix(PROMPT).decode(errors="strict").replace("\r\n","\n").rstrip("\n")
    for kind,prefix in [("compile","Compile error: "),("runtime","Luau error: ")]:
        if text.startswith(prefix):
            return kind,text[len(prefix):].removesuffix("\nstored source not run")
    return "ok",text


def exercise(args,code,variables,sector,cases,wanted):
    entries={f"/work/{c.leaf}":c.src.encode() for c in cases if c.leaf}
    counts=Counter()
    mismatches=[]
    with tempfile.TemporaryDirectory(prefix="eid56-fuzz-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        disk.write_bytes(build_image(getattr(args,"disk_blocks",384),entries,["/work"]))
        with boot(args,code,variables,root/"fuzz",disk,sector,f"m56-{sector}-{getattr(args,'run_label','compiler-fuzz')}-{args.seed:x}-{args.cases}") as s:
            s.command("eid",PROMPT,READY)
            s.command('fs.begin(); fs.write("fuzz-should-not-publish","staged"); fs.seal()',PROMPT)
            for i,(case,expect) in enumerate(zip(cases,wanted)):
                cmd=":run "+case.leaf if case.leaf else ":eval "+case.src
                require(len(cmd.encode())<256,"serial case too long")
                got=outcome(s.command(cmd,PROMPT))
                counts[case.kind]+=1
                if got!=expect:
                    digest=hashlib.sha256(case.src.encode()).hexdigest()[:12]
                    mismatches.append((i,digest,expect,got,case.src if not case.leaf else case.leaf))
                if (i+1)%64==0 or case.kind!="ok":
                    require(outcome(s.command("return 42",PROMPT))==("ok","42"),
                            f"prompt did not recover after case {i}")
            s.command(":quit",TOP,b"REVOKED runtime-error")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("generation",TOP,b"generation 0001")
        gen,files=current(disk)
        require(gen==1 and "/work/fuzz-should-not-publish" not in files,
                "failed corpus published a draft")
    status="MISMATCH" if mismatches else "PASS"
    print(f"Q35 native compiler fuzz {sector}: {len(cases)} cases "
          f"({counts['ok']} valid, {counts['compile']} compiler failures, {counts['runtime']} runtime failures), "
          f"recovery and unpublished draft verified; {len(mismatches)} differential mismatches {status}",flush=True)
    for item in mismatches[:12]:
        print(f"{sector} case={item[0]} sha256-prefix={item[1]} expected={item[2]!r} got={item[3]!r} input={item[4]!r}",flush=True)
    return len(mismatches)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--seed",type=lambda x:int(x,0),default=0xe1d056)
    p.add_argument("--cases",type=int,default=768)
    args=p.parse_args()
    if not 12<=args.cases<=2400:
        p.error("--cases must be 12 through 2400")
    args.selector="guest-native-source"
    cases=corpus(args.seed,args.cases)
    require(all(len(c.src.encode())<=65536 for c in cases),"stored case too long")
    require(all(len(c.src.encode())<256 for c in cases if not c.leaf),"serial case too long")
    digest=hashlib.sha256("\0".join(c.src for c in cases).encode()).hexdigest()
    print(f"Compiler corpus seed={args.seed:#x} sha256={digest}",flush=True)
    wanted=host_outputs(args.build_dir/"host/luau-compiler-oracle",cases)
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        runs=[pool.submit(exercise,args,code,variables,w,cases,wanted) for w in (512,4096)]
        mismatches=sum(f.result() for f in runs)
    if mismatches:
        raise SystemExit(1)


if __name__=="__main__":
    main()
