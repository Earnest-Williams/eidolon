#!/usr/bin/env python3
"""Test ring-3 object codecs against upstream LZ4 and cold Q35 observations."""
import argparse
import ctypes as C
from ctypes.util import find_library
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import random
import struct
import subprocess
import re
import tempfile

from check_boot import firmware
from check_guest_package_objects import CAT, POOL, obj
from check_guest_packages import PROMPT, current, inbox
from check_guest_native_source import frame_totals
from check_guest_worker import TOP, boot
from check_trial import require
from eid_pkg_manifest import manifest
from inspect_efs import export
from mkefs import build_image


def lz4():
    path=find_library("lz4")
    if not path:
        raise RuntimeError("Host acceptance requires upstream liblz4 (liblz4-1 or lz4-libs)")
    lib=C.CDLL(path)
    lib.LZ4_compress_default.argtypes=[C.c_char_p,C.c_void_p,C.c_int,C.c_int]
    lib.LZ4_decompress_safe.argtypes=[C.c_char_p,C.c_void_p,C.c_int,C.c_int]
    return lib


def compress(lib,data):
    raw=C.create_string_buffer(len(data)+len(data)//255+16)
    n=lib.LZ4_compress_default(data,raw,len(data),len(raw))
    require(n>0,"reference compression failed")
    return raw.raw[:n]


def literal(data):
    size=len(data)
    if size<15:
        return bytes([size<<4])+data
    q,r=divmod(size-15,255)
    return b"\xf0"+b"\xff"*q+bytes([r])+data


def differential(args, lib):
    elf=C.CDLL(str((args.build_dir/"host/object-codec.so").resolve()))
    fn=elf.oc_lz4
    fn.argtypes=[C.c_char_p,C.c_size_t,C.c_void_p,C.c_size_t]
    rng=random.Random(48)
    count=0
    for size in [0,1,4,12,13,14,15,16,254,255,256,4095,4096,8193,32768,65535,65536]:
        for data in (rng.randbytes(size),b"x"*size,(b"abcdwxyz"*((size+7)//8))[:size]):
            for block in (compress(lib,data),literal(data)):
                ref=C.create_string_buffer(size+1)
                out=C.create_string_buffer(size+16)
                C.memset(C.addressof(out)+size,0x6b,16)
                ref_n=lib.LZ4_decompress_safe(block,ref,len(block),size)
                got=fn(block,len(block),out,size)
                require(got==ref_n==size and out.raw[:size]==ref.raw[:size]==data and
                        out.raw[size:]==b"k"*16,"reference mismatch or decoded data overrun")
                count+=1
    print(f"LZ4 block parity: {count} upstream/literal vectors, 0 to 65536 bytes PASS",flush=True)


def envelope(tag, size, encoded=b""):
    return tag+struct.pack("<Q",size)+encoded


def exercise(args, lib, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid48-{logical}-") as tmp:
        root=Path(tmp)
        image=root/"state.raw"
        shared=b'return {answer=48}\n--'+b'Q'*9000
        raw=b'return {answer=480}\n'
        zeros=bytes(8192)
        valid=compress(lib,shared)
        require(valid!=literal(shared) and len(valid)<len(shared)//4,"invalid codec fixture")
        # Each invalid envelope has independent identity. The bytes are bounded
        # fixtures for refusal, not attempts to trigger memory corruption.
        oversized=b'return {answer=1}\n'
        short=b'return {answer=200}\n'
        wrong=b'return {answer=300}\n'
        invalid=[("expand",oversized,b"\x1fQ\x01\x00"+b"\xff"*300+b"\x00\x50qqqqq"),
                 ("short",short,literal(b"return 1")),
                 ("wrong",wrong,literal(wrong.replace(b"300",b"301")))]
        files={"/obj/.pool":POOL,obj(shared):envelope(b"EIDOLZ4\0",len(shared),valid)}
        files.update(inbox("1",{"main.luau":shared,"padding":zeros},name="compact"))
        files.update(inbox("1",{"main.luau":raw},name="plain"))
        # Fault fixtures go into separate versions of an unrelated name and
        # make no valid package references to the good object.
        for name,data,coded in invalid:
            files[obj(data)]=envelope(b"EIDOLZ4\0",len(data),coded)
            files.update(inbox("1",{"main.luau":data},name=name))
        package_files={"main.luau":shared,"padding":zeros}
        image.write_bytes(build_image(240,files,["/work","/system"]))
        label=f"m48-{logical}"+("-timer" if args.timer_test else "")
        def check_frames(s, baseline):
            if args.native:
                require(frame_totals(s)==baseline,"codec or caller did not restore the full frame baseline")
        def use(s, name, answer):
            baseline=frame_totals(s) if args.native else None
            s.command("eid",PROMPT)
            outcome=s.command(f'print(require("{name}").answer)',PROMPT,str(answer).encode()+b"\r\n")
            require(b"EIDOLON_CODEC_REVOKED" not in outcome,"unexpected codec fault")
            s.command(":quit",TOP,b"no sealed draft")
            check_frames(s,baseline)
        with boot(args,code,variables,root/"install",image,logical,label+"-install") as s:
            baseline=frame_totals(s) if args.native else None
            s.command("install plain 1",TOP,b"EIDOLON_PKG_INSTALLED plain 1 generation=0002")
            if args.timer_test:
                s.command("codecspin",TOP,b"EIDOLON_CODEC_TIMER_ARMED")
                out=s.command("install compact 1",TOP,b"EIDOLON_CODEC_REVOKED timer")
                require(b"EIDOLON_PKG_REFUSED payload-hash rc=09" in out,"timer didn't abort install")
                s.command("generation",TOP,b"generation 0002")
                check_frames(s,baseline)
            s.command('install-checked compact 1 require("compact").answer==48',TOP,b"EIDOLON_PKG_INSTALLED compact 1 generation=0003")
            check_frames(s,baseline)
            use(s,"plain",480)
            use(s,"compact",48)
            for name,_,_ in invalid:
                out=s.command(f"install {name} 1",TOP,b"EIDOLON_PKG_REFUSED payload-hash rc=02")
                if name=="short":
                    require(b"EIDOLON_CODEC_REJECTED length" in out,"short decode did not hit resident length check")
                check_frames(s,baseline)
            s.command("generation",TOP,b"generation 0003")
            if args.timer_test:
                s.command("codecspin",TOP,b"EIDOLON_CODEC_TIMER_ARMED")
                s.command("eid",PROMPT)
                out=s.command('local ok,e=pcall(require,"compact"); assert(not ok); print(e)',PROMPT,b"STOP")
                require(b"EIDOLON_CODEC_REVOKED timer" in out,"timer did not terminate reader's codec")
                s.command('print(require("compact").answer)',PROMPT,b"48\r\n")
                s.command(":quit",TOP,b"no sealed draft")
                check_frames(s,baseline)
        gen,selected=current(image)
        require(gen==3 and not any(p.startswith(("/pkg/expand","/pkg/short","/pkg/wrong")) for p in selected),
                "a bad object became a published package")
        with image.open("rb") as f:
            zero=root/"zero"
            export(f,selected[obj(zeros)],zero)
            require(zero.read_bytes()==envelope(b"EIDOZER\0",len(zeros)),"zero object used payload allocation")
            desc=root/"manifest"
            export(f,selected["/pkg/compact/1/manifest"],desc)
            require(desc.read_bytes()==manifest("compact","1","main.luau",package_files),"decoded reference changed")
        with boot(args,code,variables,root/"cold",image,logical,label+"-cold") as s:
            use(s,"compact",48)
            s.command('activate-checked compact 1 require("compact").answer==48',TOP,b"EIDOLON_PKG_ACTIVATED compact 1 generation=0003")
        # A physically different valid encoding has the identical content ID,
        # manifest and catalog, and starts from the same logical source.
        alt=root/"alternate.raw"
        man=manifest("compact","1","main.luau",package_files)
        catalog=f'EIDCAT1\ncompact 1 {hashlib.sha256(man).hexdigest()}\n'.encode()
        alt.write_bytes(build_image(192,{"/obj/.pool":POOL,obj(shared):envelope(b"EIDOLZ4\0",len(shared),literal(shared)),
                                        obj(zeros):envelope(b"EIDOZER\0",len(zeros)),
                                        "/pkg/compact/1/manifest":man,CAT:catalog},["/work"]))
        with boot(args,code,variables,root/"alternate",alt,logical,label+"-alternate") as s:
            use(s,"compact",48)
        if args.native:
            print(f"Q35 native codec frames {logical}: exact baseline after nested decodes and refusals PASS",
                  flush=True)
        timer=", real APIC timeout followed by live retry" if args.timer_test else ""
        print(f"Q35 package codecs {logical}: raw/zero/LZ4, alternate encodings, expansion/length/hash refusal, cold boot{timer} PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    p.add_argument("--timer-test",action="store_true")
    p.add_argument("--native",action="store_true",help="test the native Luau profile")
    p.add_argument("--broker-fs",action="store_true",help="run against the brokered native filesystem image")
    args=p.parse_args()
    args.native = args.native or args.broker_fs
    global PROMPT
    if args.native: PROMPT=b"luau> "
    args.selector="guest-native-broker-fs" if args.broker_fs else "guest-native-source" if args.native else "guest-package-codecs"
    if args.native:
        sym=subprocess.check_output(["nm",str(args.build_dir/args.selector/"guest_kernel.obj")],text=True)
        require(not re.search(r"(?m)\s[bBdD] codec_(?:pt|rx|stack|in|out)$",sym),
                "static native codec backing still linked")
    lib=lz4()
    differential(args,lib)
    code,variables=firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(exercise,args,lib,code,variables,w) for w in ([args.only] if args.only else [512,4096])]:
            job.result()


if __name__=="__main__":
    main()
