#!/usr/bin/env python3
"""Interactive Q35 test of the actual isolated C worker and NVMe publication."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import select
import subprocess
import tempfile
import time

from check_boot import firmware
from check_trial import require
from inspect_efs import evaluate, export
from mkefs import build_image

TOP=b"eidolon> "
WORK=b"eid-c> "


class Serial:
    def __init__(self, vm):
        self.vm=vm
        self.log=bytearray()
        self.offset=0

    def wait(self, marker):
        until=time.monotonic()+25
        while True:
            found=self.log.find(marker,self.offset)
            if found>=0:
                end=found+len(marker)
                part=bytes(self.log[self.offset:end])
                self.offset=end
                return part
            if time.monotonic()>until:
                raise RuntimeError(f"missing serial {marker!r}: {self.log[-4500:]!r}")
            ready,_,_=select.select([self.vm.stdout],[],[],.25)
            if not ready:
                continue
            b=os.read(self.vm.stdout.fileno(),8192)
            if not b:
                raise RuntimeError(f"serial ended before {marker!r}: {self.log[-4500:]!r}")
            self.log.extend(b)

    def command(self, cmd, result, marker=None):
        self.vm.stdin.write(cmd.encode()+b"\r"); self.vm.stdin.flush()
        msg=self.wait(result)
        if marker:
            require(marker in msg,f"{cmd}: {marker!r} not found in {msg!r}")
        return msg


def lose_newest_root(disk):
    """Between boots, damage only the selected root of a disposable image."""
    with disk.open("r+b") as f:
        report = evaluate(f)
        bank = next(b for b in report["banks"] if b["valid"] and b["generation"] == report["selected"])
        f.seek(bank["superblock"] * 4096 + 32)
        root = int.from_bytes(f.read(8), "little")
        f.seek(root * 4096 + 200)
        byte = f.read(1)
        require(len(byte) == 1, "fixture root not found")
        f.seek(-1, 1)
        f.write(bytes([byte[0] ^ 1]))
    return bank["generation"]


def command(args, code, variables, root, disk, logical):
    root.mkdir()
    esp=root/"esp/EFI/BOOT"
    esp.mkdir(parents=True)
    shutil.copyfile(args.build_dir/getattr(args,"selector","guest-worker")/"BOOTX64.EFI",esp/"BOOTX64.EFI")
    var=root/"vars"
    shutil.copyfile(variables,var)
    escaped_disk=str(disk).replace(",",",,")
    injection = getattr(args, "state_injection", None)
    if injection:
        escaped_injection = str(injection).replace(",", ",,")
        escaped_disk = f"blkdebug:{escaped_injection}:{escaped_disk}"
    esp_drive = (f"readonly=on,file=fat:{root/'esp'}" if getattr(args, "protect_esp", False)
                 else f"file=fat:rw:{root/'esp'}")
    esp_device = ("virtio-blk-pci,drive=esp,disable-legacy=on,bus=pcie.0,addr=0x07,bootindex=1"
                  if getattr(args, "protect_esp", False) else "ide-hd,drive=esp,bus=ide.0,bootindex=1")
    state_ro = "readonly=on," if getattr(args, "protect_state", False) else ""
    qmp = root / "qmp" if getattr(args, "qmp_pipe", False) else None
    if qmp:
        for suffix in (".in", ".out"):
            os.mkfifo(str(qmp) + suffix, 0o600)
    return [args.qemu,"-machine",args.machine,"-accel",getattr(args,"accel","tcg"),"-cpu",getattr(args,"cpu","Haswell"),"-smp",str(getattr(args,"smp",1)),"-m",str(getattr(args,"memory",512)),
         "-nodefaults","-display","none","-monitor","none","-nic","none",
         "-serial","stdio",
         "-drive",f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
         "-drive",f"if=pflash,format=raw,unit=1,file={var}",
         "-drive",f"if=none,id=esp,format=raw,{esp_drive}",
         "-device",esp_device,
         "-drive",f"if=none,id=state,format=raw,cache=writeback,{state_ro}file={escaped_disk}",
         "-device","nvme,id=nv,serial=EIDOLON-M39,bus=pcie.0,addr=0x06",
         "-device",f"nvme-ns,bus=nv,drive=state,nsid=7,logical_block_size={logical},physical_block_size={logical}"] + (["-qmp", f"pipe:{qmp}"] if qmp else []) + list(getattr(args,"qemu_extra",()))
@contextmanager
def boot(args, code, variables, root, disk, logical, name):
    cmd=command(args,code,variables,root,disk,logical)
    last=None
    with (root/"stderr").open("w+") as err, subprocess.Popen(cmd,stdin=subprocess.PIPE,
                   stdout=subprocess.PIPE,stderr=err) as vm:
        try:
            last=Serial(vm)
            start=last.wait(getattr(args,"prompt",TOP))
            require(b"EIDOLON_KERNEL_OK post-exit-boot-services" in start and
                    b"EIDOLON_GUEST_READY" in start and
                    f"EIDOLON_FS_NVME ns=00000007 sector={logical:04x}".encode() in start,"native setup")
            if getattr(args,"prompt",TOP)==TOP and not getattr(args,"echo",False):
                # Old scripts assert output-only markers. Do not mistake echoed
                # command bytes for the guest's reply.
                last.command("echo off",TOP,b"console echo off\r\n")
            yield last
        except Exception as exc:
            err.seek(0)
            detail = err.read().strip()
            if detail:
                exc.add_note("QEMU stderr: " + detail)
            raise
        finally:
            if last:
                logs=args.build_dir/"serial"
                logs.mkdir(parents=True,exist_ok=True)
                (logs/f"{name if name.startswith(('m40-','m41-','m42-','m43-','m44-','m45-','m46-','m47-','m48-','m49-','m50-','m51-','m52-','m53-','m54-','m55-','m56-','m98-')) else 'm39-'+name}.log").write_bytes(last.log)
            if vm.poll() is None:
                vm.terminate()
                try: vm.wait(timeout=3)
                except subprocess.TimeoutExpired: vm.kill(); vm.wait()


def profile(args, code, variables, logical):
    with tempfile.TemporaryDirectory(prefix=f"eid39-{logical}-") as p:
        root=Path(p)
        image=root/"fs.raw"
        original=build_image(192,{"/system/keep":b"baseline","/work/hello":b"seed"})
        image.write_bytes(original)
        with boot(args,code,variables,root/"live",image,logical,f"{logical}-live") as s:
            s.command("eid",WORK,b"eid C worker")
            rejected=s.command("read h\u00e9ello",WORK,b"input rejected: unsupported byte 0xc3")
            require(b"seed\r\n" not in rejected,"C worker acted on rejected input")
            s.command("cpl",WORK,b"cpl 3")
            s.command("read hello",WORK,b"seed\r\n")
            s.command("read /system/keep",WORK,b"storage error 11")
            s.command("publish",WORK,b"storage error 11")
            s.command("begin",WORK,b"ok")
            s.command("write failed timer",WORK,b"ok")
            s.command("seal",WORK,b"ok")
            s.command("burn",TOP,b"EIDOLON_GUEST_REVOKED timer")
            s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==original,"timer-killed worker changed disk")

            for op,witness in (("guard",b"stack-overflow"),("badop",b"fault=06 error=0000"),
                               ("supervisor",b"cr2=0000000000001000"),("codewrite",b"fault=0e error=0007"),
                               ("dataexec",b"fault=0e error=0015"),("port",b"fault=0d error=0000"),
                               ("fastcall",b"fault=06 error=0000")):
                s.command("eid",WORK)
                s.command("begin",WORK,b"ok")
                s.command("write failed fault",WORK,b"ok")
                s.command("seal",WORK,b"ok")
                s.command(op,TOP,witness)
                s.command("commit",TOP,b"EIDOLON_GUEST_NOT_PUBLISHED")
            require(image.read_bytes()==original,"faulted worker changed disk")

            s.command("eid",WORK)
            s.command("read failed",WORK,b"storage error 4")
            s.command("begin",WORK,b"ok")
            s.command("write evidence ring3 durable",WORK,b"ok")
            s.command("read evidence",WORK,b"ring3 durable")
            s.command("seal",WORK,b"ok")
            s.command("exit",TOP,b"EIDOLON_GUEST_DRAFT_READY")
            require(image.read_bytes()==original,"seal published early")
            s.command("eid",TOP,b"commit or discard")
            s.command("commit",TOP,b"EIDOLON_GUEST_PUBLISHED generation=0002")
            s.command("reboot",TOP,b"EIDOLON_GUEST_READY")
            s.command("eid",WORK)
            s.command("read evidence",WORK,b"ring3 durable")
            s.command("read failed",WORK,b"storage error 4")
            s.command("exit",TOP,b"no sealed draft")
        before=image.read_bytes()
        with boot(args,code,variables,root/"cold",image,logical,f"{logical}-cold") as s:
            s.command("eid",WORK)
            s.command("read evidence",WORK,b"ring3 durable")
            s.command("generation",WORK,b"generation 2")
            s.command("exit",TOP,b"no sealed draft")
        require(image.read_bytes()==before,"cold read changed disk")
        with image.open("rb") as f:
            report=evaluate(f)
            require(report["selected"]==2,"wrong final generation")
            data=next(b["files"] for b in report["banks"] if b.get("valid") and b["generation"]==2)
            require("/work/failed" not in data,"discarded path visible")
            dest=root/"export"
            export(f,data["/work/evidence"],dest)
            require(dest.read_bytes()==b"ring3 durable","export mismatch")
        print(f"Q35 NVMe {logical}: CPL3 worker, timer/fault revocation, explicit publication and warm/cold reboot PASS",flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine",required=True)
    p.add_argument("--build-dir",type=Path,required=True)
    p.add_argument("--qemu",default=os.environ.get("QEMU","qemu-system-x86_64"))
    p.add_argument("--only",type=int,choices=[512,4096])
    p.add_argument("--console",type=Path,help="interactive QEMU serial with an existing disposable image")
    args=p.parse_args()
    code,variables=firmware()
    if args.console:
        if args.console.is_symlink() or not args.console.is_file():
            p.error("interactive mode requires a regular, disposable image file")
        with tempfile.TemporaryDirectory(prefix="eid39-console-") as d:
            cmd=command(args,code,variables,Path(d)/"guest",args.console.resolve(),args.only or 512)
            try: raise SystemExit(subprocess.call(cmd))
            except KeyboardInterrupt: raise SystemExit(130)
    values=[args.only] if args.only else [512,4096]
    with ThreadPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(profile,args,code,variables,s) for s in values]: job.result()


if __name__=="__main__":
    main()
