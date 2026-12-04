#!/usr/bin/env python3
"""Compile serial/committed EidolonFS source using the native Luau compiler."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess
import struct
import tempfile

from check_boot import firmware
from check_guest_packages import current
from check_guest_worker import TOP, boot
from check_trial import require
from mkefs import build_image

PROMPT=b"luau> "
READY=b"EIDOLON_NATIVE_LUAU SOURCE CPL3 interpreter only"
FIRST_CHILD=1<<62


def image_load_pages(path):
    elf=path.read_bytes()
    phoff=struct.unpack_from("<Q",elf,32)[0]
    width,count=struct.unpack_from("<HH",elf,54)
    return sum((va+size+4095)//4096-va//4096
               for i in range(count)
               for kind,_,_,va,_,_,size,_ in [struct.unpack_from("<II6Q",elf,phoff+i*width)]
               if kind==1)


def require_image_release(log, pages, lifetimes):
    rows=re.findall(rb"EIDOLON_IMAGE_FRAMES_RELEASE before=([0-9a-f]+) after=([0-9a-f]+) owner=([0-9a-f]+)",log)
    require([tuple(int(v,16) for v in row) for row in rows]==
            [(pages,0,owner) for owner in range(FIRST_CHILD,FIRST_CHILD+lifetimes)],
            f"native executable frames not fully returned: {rows!r}")
    stacks=re.findall(rb"EIDOLON_STACK_FRAMES_RELEASE before=([0-9a-f]+) after=([0-9a-f]+) owner=([0-9a-f]+)",log)
    require([tuple(int(v,16) for v in row) for row in stacks]==
            [(256,0,owner) for owner in range(FIRST_CHILD,FIRST_CHILD+lifetimes)],
            f"native stack frames not fully returned: {stacks!r}")


    controls=re.findall(rb"EIDOLON_CONTROL_FRAMES_RELEASE before=([0-9a-f]+) after=([0-9a-f]+) owner=([0-9a-f]+)",log)
    require([tuple(int(v,16) for v in row) for row in controls]==
            [(34,0,owner) for owner in range(FIRST_CHILD,FIRST_CHILD+lifetimes)],
            f"native mailbox or page tables not fully returned: {controls!r}")


def frame_totals(s):
    msg=s.command("memory",TOP,b"frames total=")
    row=re.search(rb"frames total=(\d+) runs=\d+ free=(\d+) owned=(\d+) quarantined=(\d+) "
                  rb"dirty=(\d+) dma=(\d+) loaned=(\d+) owners=(\d+)\r?\n",msg)
    require(row is not None,f"missing or invalid frame statistics: {msg!r}")
    return tuple(int(v) for v in row.groups())


def worker_lifetimes(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid-native-lifetimes-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        original=build_image(224,{"/work/input":b"x"*4095+b"Z"})
        disk.write_bytes(original)
        laps=104
        with boot(args,code,variables,root/"live",disk,sector,f"m56-{sector}-lifetimes") as s:
            baseline=frame_totals(s)
            total,free,owned,quarantine,dirty,dma,loaned,_=baseline
            require(total==free+owned and quarantine==dirty==loaned==0 and dma==5,
                    f"unexpected resident baseline: {baseline}")
            for i in range(laps):
                s.command("eid",PROMPT,READY)
                if i%26==0:
                    # An entire 4096-byte request/reply crosses the mailbox
                    # page boundary; the terminal byte is on the other page.
                    s.command('local d=fs.read("input",0,4096); assert(#d==4096 and d:sub(-1)=="Z"); print("cross-page")',
                              PROMPT,b"cross-page")
                s.command(":quit",TOP,b"no sealed draft")
                require(frame_totals(s)==baseline,f"fixed or dynamic frame leak after worker {i+1}")
            require_image_release(s.log,args.image_pages,laps)
        require(disk.read_bytes()==original,"lifetime checks wrote unexpected bytes")
        print(f"Q35 native worker lifetimes {sector}: {laps} complete launches, cross-page mailbox, all frames returned PASS",
              flush=True)


def exercise(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid56-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        valid=(b"-- nested blocks and a type annotation\nlocal n: number = 10\n"
               b"for i=1,5 do n += i end\nreturn n\n")
        compile_error=b"repeat\n if flag then continue end\n local n=false\nuntil n\n"
        disk.write_bytes(build_image(224,{"/work/example.luau":valid,
                                           "/work/compiler-error.luau":compile_error,
                                           "/system/private.luau":b"return 999"}))
        tag=int(hashlib.sha256(tmp.encode()).hexdigest()[:4],16)
        expr=f'local n: number = {tag}; n += 7; return n'
        result=str(tag+7).encode()+b"\r\n"
        label=f"m56-{sector}"+("-demand" if args.selector=="guest-native-demand" else "")
        with boot(args,code,variables,root/"live",disk,sector,label+"-live") as s:
            baseline=frame_totals(s)
            s.command("eid",PROMPT,READY)
            s.command(expr,PROMPT,result)
            s.command(":run example.luau",PROMPT,b"25\r\n")
            # M98: os holds only the clock functions; no process, file or environment access.
            s.command('local k={} for n in pairs(os) do table.insert(k,n) end table.sort(k) '
                      'assert(table.concat(k,",")=="clock,date,difftime,time" and io==nil and fs.commit==nil); '
                      'print("scope")',PROMPT,b"scope")
            s.command('fs.begin(); fs.write("failed","return 314159"); fs.seal()',PROMPT)
            # Read your own writes: the shell runs its sealed, unpublished draft.
            s.command(":run failed",PROMPT,b"314159\r\n")
            s.command("local =",PROMPT,b"Compile error:")
            s.command(":run compiler-error.luau",PROMPT,b"continue statement")
            s.command(expr,PROMPT,result)
            s.command(":quit",TOP,b"REVOKED runtime-error")
            require(frame_totals(s)==baseline,"revoked worker leaked frames")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("generation",TOP,b"generation 0001")

            s.command("eid",PROMPT,READY)
            s.command(":run /system/private.luau",PROMPT,b"stored source not run")
            s.command(":quit",TOP,b"REVOKED runtime-error")
            require(frame_totals(s)==baseline,"revoked worker leaked frames")
            s.command("eid",PROMPT,READY)
            s.command('fs.begin(); fs.write("failed","deadline"); fs.seal()',PROMPT)
            s.command("pcall(function() while true do end end)",PROMPT,b"native Luau deadline")
            s.command(":quit",TOP,b"REVOKED runtime-error")
            require(frame_totals(s)==baseline,"revoked worker leaked frames")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("eid",PROMPT,READY)
            s.command('fs.begin(); fs.write("failed","oom"); fs.seal()',PROMPT)
            s.command(':eval return #string.rep("a",5*1024*1024)',PROMPT,b"not enough memory")
            s.command(expr,PROMPT,result)
            s.command(":quit",TOP,b"REVOKED runtime-error")
            require(frame_totals(s)==baseline,"revoked worker leaked frames")
            s.command("commit",TOP,b"NOT_PUBLISHED")
            s.command("generation",TOP,b"generation 0001")
            s.command("eid",PROMPT,READY)
            s.command(f'fs.begin(); fs.write("authored.luau", "return {tag+7}"); fs.seal()',
                      PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            require(frame_totals(s)==baseline,"successful worker leaked frames")
            s.command("generation",TOP,b"generation 0001")
            s.command("commit",TOP,b"PUBLISHED generation=0002")
            rows=re.findall(rb"EIDOLON_BACKING_RELEASE before=([0-9a-f]+) peak=([0-9a-f]+) "
                            rb"after=([0-9a-f]+) extents=[0-9a-f]+ owner=([0-9a-f]+)",s.log)
            require(len(rows)==5 and all(int(before,16)>0 and int(after,16)==0 and
                                       int(owner,16)==i for i,(before,peak,after,owner)
                                       in enumerate(rows,FIRST_CHILD)), "worker leases not drained and renewed")
            require_image_release(s.log,args.image_pages,5)
        gen,index=current(disk)
        require(gen==2 and "/work/authored.luau" in index and "/work/failed" not in index,
                "unintended publication")
        with boot(args,code,variables,root/"cold",disk,sector,label+"-cold") as s:
            s.command("eid",PROMPT,READY)
            s.command(":run authored.luau",PROMPT,result)
            s.command(":quit",TOP,b"no sealed draft")
            require_image_release(s.log,args.image_pages,1)
        print(f"Native fixed backing {sector}: {args.image_pages} image, 256 stack and 34 control pages returned in each of 6 lifetimes",flush=True)
        print(f"Q35 native source {sector}: typed Luau, stored source, compiler unwind,"
              " deadline/OOM rollback, distinct drained owners, scoped commit and cold rerun PASS",flush=True)


def shell(args, code, variables, sector):
    with tempfile.TemporaryDirectory(prefix="eid57-") as tmp:
        root=Path(tmp)
        disk=root/"state.raw"
        disk.write_bytes(build_image(224,{"/work/context.luau":b"counter+=2; return counter"}))
        tag=f"m56-{sector}-m57-repl"+("-demand" if args.selector=="guest-native-demand" else "")
        more=b"...> "
        with boot(args,code,variables,root/"live",disk,sector,tag) as s:
            s.command("eid",PROMPT,READY)
            s.command("counter=4; local hidden=9",PROMPT)
            s.command("local saved=math.abs; math={abs=function() return 71 end}; original_abs=saved",PROMPT)
            s.command("math.abs(-3), original_abs(-3), hidden",PROMPT,b"71\t3\tnil\r\n")
            s.command("function advance(by)",more)
            s.command("counter += by",more)
            s.command("end",PROMPT)
            s.command("1 +",more)
            s.command("2",PROMPT,b"3\r\n")
            s.command("advance(5)",PROMPT)
            s.command(":run context.luau",PROMPT,b"11\r\n")
            s.command("if true then",more)
            s.command(":cancel",PROMPT)
            s.command("counter",PROMPT,b"11\r\n")
            s.command("assert(loadstring==nil and getfenv==nil and setfenv==nil and type(require)=='function')",PROMPT)
            s.command('assert(not pcall(function() fs.read="/bad" end)); assert(not pcall(fs.read,"../outside"))',PROMPT)
            s.command('fs.begin(); fs.mkdir("scripts"); fs.write("scripts/large.luau","--"..string.rep("x",4094))',PROMPT)
            s.command('fs.write_at("scripts/large.luau",4096,"\\nreturn 17")',PROMPT)
            s.command('fs.stat("scripts").kind, fs.stat("scripts/large.luau").size',PROMPT,b"directory\t4106\r\n")
            s.command('fs.read("scripts/large.luau",4097,9), fs.generation()',PROMPT,b"return 17\t1\r\n")
            s.command('assert(not pcall(fs.read,"scripts/large.luau",0.5)); fs.discard()',PROMPT)
            s.command('assert(not pcall(fs.stat,"scripts")); fs.begin(); fs.mkdir("scripts")',PROMPT)
            s.command('fs.write("scripts/large.luau","--"..string.rep("x",4094)); fs.write_at("scripts/large.luau",4096,"\\nreturn 17"); fs.seal()',PROMPT)
            s.command(":quit",TOP,b"DRAFT_READY")
            s.command("generation",TOP,b"generation 0001")
            s.command("commit",TOP,b"PUBLISHED generation=0002")
        with boot(args,code,variables,root/"cold",disk,sector,tag+"-cold") as s:
            s.command("eid",PROMPT,READY)
            s.command("counter, fs.generation()",PROMPT,b"nil\t2\r\n")
            s.command(":run scripts/large.luau",PROMPT,b"17\r\n")
            s.command('fs.begin(); fs.write("ruined","must stay private"); fs.seal()',PROMPT)
            s.command('pcall(function() print(string.rep("x",65537)) end)',PROMPT,b"output budget exceeded")
            s.command("7*6",PROMPT,b"42\r\n")
            s.command("counter=9",PROMPT)
            s.command(":reset",PROMPT)
            s.command("counter, math.abs(-8)",PROMPT,b"nil\t8\r\n")
            s.command(":quit",TOP,b"REVOKED runtime-error")
            s.command("commit",TOP,b"NOT_PUBLISHED")
        gen, files=current(disk)
        require(gen==2 and "/work/scripts/large.luau" in files and "/work/ruined" not in files,
                "native shell draft safety")
        print(f"Q35 native REPL {sector}: state, globals shadowing, multiline, cancel, reset, "
              "scoped filesystem, cold-run and recoverable output with publication denied PASS", flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--demand",action="store_true",help="use the on-demand backing profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-demand" if args.demand else "guest-native-source"
    elf=args.build_dir/"guest"/("native-demand.elf" if args.demand else "native-source.elf")
    args.image_pages=image_load_pages(elf)
    require(0<args.image_pages<=1024,"unexpected native image size")
    headers=subprocess.check_output(["readelf","-lW",str(elf)],text=True)
    require(not any(x in headers for x in ("INTERP","DYNAMIC","TLS","RWE"))
            and ".eh_frame_hdr" in subprocess.check_output(["readelf","-SW",str(elf)],text=True),"unexpected ELF dependencies or absent unwind table")
    require(not subprocess.check_output(["nm","-u",str(elf)],text=True).strip(),"unresolved ELF import")
    instr=subprocess.check_output(["objdump","-d","-j",".text",str(elf)],text=True)
    for line in instr.splitlines():
        if re.match(r"^\s*[0-9a-f]+:\s",line) and len(line.split("\t"))>2:
            ins=line.split("\t")[-1].strip()
            require(not re.search(r"\b(syscall|sysenter)\b|%[fg]s:",ins),"foreign syscall/TLS instruction: "+line)
    syms=subprocess.check_output(["nm","-C",str(elf)],text=True)
    require(" luau_compile" in syms and " nl_good" not in syms,"compiler missing or fixture embedded")
    kernel=subprocess.check_output(["nm",str(args.build_dir/args.selector/"guest_kernel.obj")],text=True)
    require("gu_personality_blob" not in kernel,"Linux personality linked")
    require(not re.search(r"(?m)\s[bBdD] (?:user_stack|mail|pages)$",kernel),
            "static native worker stack, mailbox or high table still linked")
    runtime=subprocess.check_output(["nm",str(args.build_dir/args.selector/"runtime.obj")],text=True)
    require("anon_low" not in runtime and "anon_high" not in runtime and
            not re.search(r"(?m)\s[bBdD] image$",runtime) and " U fp_open_incarnation" in runtime and
            " U fp_take_many" in runtime,"native source has eager arenas or no seed allocation")
    print("Native source ELF: compiler and unwind records, no imports, syscall, TLS or personality PASS",flush=True)
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        checks=(exercise,shell) if args.broker_fs or args.demand else (exercise,shell,worker_lifetimes)
        for check in checks:
            for job in [pool.submit(check,args,code,variables,w) for w in (512,4096)]:
                job.result()


if __name__=="__main__":
    main()
